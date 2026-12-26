// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_EXPORT_LATEX_PAIR_H
#define INKSCAPE_UI_DIALOG_EXPORT_LATEX_PAIR_H

#include <array>
#include <cerrno>
#include <optional>
#include <stdexcept>
#include <string>
#include <glib/gstdio.h>
#include <glibmm/convert.h>
#include <glibmm/miscutils.h>
#include "extension/export-report.h"
#include "util/scope_exit.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace Inkscape::UI::Dialog::ExportPlanning {

// LaTeX embeds the graphic's basename. Generate both files together under
// their final names in an empty directory on the destination filesystem.
class LatexPair
{
    struct Stamp {
        guint64 volume, id, size, modified;
        bool operator==(Stamp const &) const = default;
    };
    struct Part {
        std::string target, stage, backup;
        std::optional<Stamp> original, generated;
        bool saved = false;
        bool published = false;
    };
    std::array<Part, 2> _parts;
    std::string _dir;
    std::optional<Stamp> _folder;

    static std::runtime_error changed()
    {
        return std::runtime_error(_("The graphic or its LaTeX companion changed. Review replacements before exporting."));
    }

#ifdef _WIN32
    static std::wstring wide(std::string const &path)
    {
        auto name = g_utf8_to_utf16(path.c_str(), -1, nullptr, nullptr, nullptr);
        if (!name) throw changed();
        auto free_name = scope_exit([&] { g_free(name); });
        return reinterpret_cast<wchar_t const *>(name);
    }
#endif

    // Refuse links (including dangling ones), directories and special files.
    // Capture identity as well as size and modification time before the
    // extension runs and pumps events.
    static std::optional<Stamp> inspect(std::string const &path, bool directory = false)
    {
#ifdef _WIN32
        auto handle = CreateFileW(wide(path).c_str(), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) return {};
            throw changed();
        }
        auto close = scope_exit([&] { CloseHandle(handle); });
        BY_HANDLE_FILE_INFORMATION st;
        if (!GetFileInformationByHandle(handle, &st) || GetFileType(handle) != FILE_TYPE_DISK ||
            (st.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(st.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) throw changed();
        auto number = [](DWORD high, DWORD low) { return (guint64(high) << 32) | low; };
        auto id = number(st.nFileIndexHigh, st.nFileIndexLow);
        if (directory) return Stamp{st.dwVolumeSerialNumber, id, 0, 0};
        return Stamp{st.dwVolumeSerialNumber, id, number(st.nFileSizeHigh, st.nFileSizeLow),
                     number(st.ftLastWriteTime.dwHighDateTime, st.ftLastWriteTime.dwLowDateTime)};
#else
        GStatBuf st;
        if (g_lstat(path.c_str(), &st) != 0) {
            if (errno == ENOENT) return {};
            throw changed();
        }
        if (directory && S_ISDIR(st.st_mode)) return Stamp{guint64(st.st_dev), guint64(st.st_ino), 0, 0};
        if (directory || !S_ISREG(st.st_mode)) throw changed();
        auto modified = guint64(st.st_mtime) * 1000000000;
#if defined(__linux__)
        modified += st.st_mtim.tv_nsec;
#elif defined(__APPLE__)
        modified += st.st_mtimespec.tv_nsec;
#endif
        return Stamp{guint64(st.st_dev), guint64(st.st_ino), guint64(st.st_size), modified};
#endif
    }

    // A callback may have moved our temporary directory. Never use its
    // old path for cleanup or recovery if it now names something else.
    bool own_directory() const noexcept
    {
        try {
            return _folder && inspect(_dir, true) == _folder;
        } catch (...) {
            return false;
        }
    }

    // An intervening arrival must never be replaced, including on rollback.
    static bool move_to_free_name(std::string const &from, std::string const &to)
    {
#ifdef _WIN32
        return MoveFileW(wide(from).c_str(), wide(to).c_str());
#else
        // A plain rename can overwrite a file that appeared after inspect().
        if (::link(from.c_str(), to.c_str()) != 0) return false;
        if (g_unlink(from.c_str()) == 0) return true;
        g_unlink(to.c_str());
        return false;
#endif
    }

    bool restore() noexcept
    {
        if (!own_directory()) return false;
        bool ok = true;
        for (auto const &part : _parts) {
            try {
                if (part.published) {
                    auto current = inspect(part.target);
                    if (current && (current != part.generated || !move_to_free_name(part.target, part.stage))) ok = false;
                }
                if (part.saved && !move_to_free_name(part.backup, part.target)) ok = false;
            } catch (...) {
                ok = false;
            }
        }
        return ok;
    }

public:
    LatexPair(std::string const &path, bool graphic_exists, bool companion_exists)
    {
        _parts[0].target = path;
        _parts[1].target = path + "_tex";
        for (auto &part : _parts) part.original = inspect(part.target);
        if (bool(_parts[0].original) != graphic_exists || bool(_parts[1].original) != companion_exists) throw changed();
        _dir = Glib::build_filename(Glib::path_get_dirname(path), ".proof-XXXXXX");
        if (!g_mkdtemp(_dir.data())) throw std::runtime_error(_("Could not create the temporary LaTeX export folder."));
        try {
            _folder = inspect(_dir, true);
            if (!_folder) throw changed();
            for (auto &part : _parts) part.stage = Glib::build_filename(_dir, Glib::path_get_basename(part.target));
            _parts[0].backup = Glib::build_filename(_dir, "previous-graphic");
            _parts[1].backup = Glib::build_filename(_dir, "previous-companion");
        } catch (...) {
            g_rmdir(_dir.c_str());
            throw;
        }
    }
    LatexPair(LatexPair const &) = delete;
    LatexPair &operator=(LatexPair const &) = delete;

    ~LatexPair()
    {
        if (!own_directory()) return;
        for (auto const &part : _parts) g_unlink(part.stage.c_str());
        // Never remove an unrestored original. A nonempty directory stays.
        g_rmdir(_dir.c_str());
    }

    std::string const &graphic() const { return _parts.front().stage; }

    void check_output()
    {
        if (!own_directory()) throw changed();
        for (auto &part : _parts) {
            part.generated = inspect(part.stage);
            if (!part.generated || !part.generated->size) {
                throw std::runtime_error(_("The writer did not produce both the graphic and its LaTeX companion."));
            }
        }
    }

    void publish(std::string const &filename, Extension::ExportReport &report)
    {
        if (!own_directory()) throw changed();
        for (auto const &part : _parts) {
            if (inspect(part.target) != part.original || inspect(part.stage) != part.generated) throw changed();
        }
        try {
            for (auto &part : _parts) {
                if (!part.original) continue;
                if (!move_to_free_name(part.target, part.backup)) throw changed();
                part.saved = true;
                if (inspect(part.backup) != part.original) throw changed();
            }
            for (auto &part : _parts) {
                if ((&part == &_parts[1] && Extension::export_test_failure("latex-companion", filename)) ||
                    !move_to_free_name(part.stage, part.target)) {
                    throw std::runtime_error(_("Could not publish the graphic and its LaTeX companion."));
                }
                part.published = true;
            }
        } catch (...) {
            if (!restore()) {
                throw std::runtime_error(Glib::ustring::compose(
                    _("Could not restore the LaTeX export. Check the destination and the recovery folder %1."),
                    Glib::filename_to_utf8(_dir)).raw());
            }
            throw;
        }
        for (auto const &part : _parts) {
            if (part.saved && g_unlink(part.backup.c_str()) != 0) {
                report.add(filename, Glib::ustring::compose(_("A previous file remains in %1."),
                                                           Glib::filename_to_utf8(_dir)).raw(), Extension::Severity::Warning);
            }
        }
    }
};

} // namespace Inkscape::UI::Dialog::ExportPlanning
#endif
