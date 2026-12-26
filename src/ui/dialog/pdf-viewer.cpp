// SPDX-License-Identifier: GPL-2.0-or-later
#include "pdf-viewer.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <giomm/appinfo.h>
#include <giomm/file.h>
#include <glib/gstdio.h>
#include "io/link-policy.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace Inkscape::UI::Dialog {

bool local_pdf_destination(std::string const &path)
{
    if (path.size() < 5 || path.find('\0') != std::string::npos || !g_path_is_absolute(path.c_str()) ||
        path.starts_with("//") ||
        g_ascii_strcasecmp(path.c_str() + path.size() - 4, ".pdf") != 0 || !IO::network_share(path).empty()) {
        return false;
    }
#ifdef _WIN32
    // A drive letter can refer to a network mapping. Never send a device
    // path or an alternate data stream to the system file association.
    if (!g_ascii_isalpha(path[0]) || path[1] != ':' || path.find(':', 2) != std::string::npos) return false;
    char const drive[] = {path[0], ':', '\\', 0};
    auto const type = GetDriveTypeA(drive);
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK) return false;
#endif
    return true;
}

bool can_view_pdf(std::string const &path)
{
    if (!local_pdf_destination(path) || g_file_test(path.c_str(), G_FILE_TEST_IS_SYMLINK) ||
        !g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR)) return false;

    auto *file = g_fopen(path.c_str(), "rb");
    if (!file) return false;
    char header[5];
    auto const n = std::fread(header, 1, sizeof(header), file);
    std::fclose(file);
    return n == sizeof(header) && std::memcmp(header, "%PDF-", sizeof(header)) == 0;
}

bool view_pdf(std::string const &path)
{
    // This is a separate UI action. A viewer failure must not turn a
    // successful save into an export error or cause an overwrite retry.
    try {
        if (!can_view_pdf(path)) return false;
        return Gio::AppInfo::launch_default_for_uri(Gio::File::create_for_path(path)->get_uri());
    } catch (Glib::Error const &) {
        return false;
    } catch (std::exception const &) {
        return false;
    }
}

} // namespace Inkscape::UI::Dialog
