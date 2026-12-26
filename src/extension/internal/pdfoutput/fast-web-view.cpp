// SPDX-License-Identifier: GPL-2.0-or-later
/** Optional local linearization of completed standalone PDFs. */

#include "pdf-output.h"

#include <glibmm/i18n.h>
#include <stdexcept>

#ifdef _WIN32
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <windows.h>

#include "util/scope_exit.h"
#endif

namespace Inkscape::Extension::Internal {

#ifdef _WIN32
namespace {

namespace fs = std::filesystem;

// Exactly the x64 program and its non-system imports from the signed
// qpdf-12.4.4-msvc64.zip release. There is no search or download step.
struct Component {
    wchar_t const *name;
    DWORD size;
    std::string_view sha256;
};
constexpr Component files[] = {
    {L"qpdf.exe", 19456, "0e55f6c92032a4619b7018100142f930d8beaa37594527a09f9cc4875834e3de"},
    {L"qpdf30.dll", 7424512, "9f23116d9369736490ae1aa8523935e1147ad80cff8b6e223fd86801af78b0ef"},
    {L"msvcp140.dll", 652136, "59d325227321d52b9a523ea401ce6787a5d59f78229a0ff3a6f124e5d3445685"},
    {L"vcruntime140.dll", 176488, "eb1ee979bf02324712346e5bdbfc59c785388bc50d18cc2688aae4b0734915a0"},
    {L"vcruntime140_1.dll", 50544, "a14b4a42a2c6df04d6d53a8340816023d953406f7f3d94996c7cab30c414ff63"},
};

bool matches(HANDLE file, Component const &expected)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info) || info.nFileSizeHigh || info.nFileSizeLow != expected.size ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;

    auto *sum = g_checksum_new(G_CHECKSUM_SHA256);
    auto cleanup = scope_exit([&] { g_checksum_free(sum); });
    std::array<guchar, 65536> data;
    DWORD count;
    do {
        if (!ReadFile(file, data.data(), data.size(), &count, nullptr)) return false;
        g_checksum_update(sum, data.data(), count);
    } while (count);
    return g_checksum_get_string(sum) == expected.sha256;
}

class Helper
{
public:
    Helper() = default;
    Helper(Helper const &) = delete;
    Helper &operator=(Helper const &) = delete;
    ~Helper()
    {
        for (auto handle : _handles) {
            if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        }
    }

    // Keep the checked files open denying writes and replacement through both launches.
    bool open()
    {
        std::array<wchar_t, 32768> module;
        auto const length = GetModuleFileNameW(nullptr, module.data(), module.size());
        if (!length || length >= module.size()) return false;
        _dir = fs::path(module.data()).parent_path() / L"qpdf";
        auto const attributes = GetFileAttributesW(_dir.c_str());
        if (!_dir.is_absolute() || attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        std::error_code ec;
        unsigned count = 0;
        for (auto it = fs::directory_iterator(_dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (++count > std::size(files)) return false;
        }
        if (ec || count != std::size(files)) return false;
        for (unsigned i = 0; i < std::size(files); ++i) {
            _handles[i] = CreateFileW((_dir / files[i].name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (_handles[i] == INVALID_HANDLE_VALUE || !matches(_handles[i], files[i])) return false;
        }
        return true;
    }

    bool run(fs::path const &input, fs::path const &output = {}) const
    {
        // The arguments are only absolute paths to our two .pdf drafts. Neither can
        // end in a backslash or start with an option or response-file marker.
        auto const exe = _dir / files[0].name;
        auto quote = [](fs::path const &path) {
            if (!path.is_absolute() || path.native().find(L'"') != std::wstring::npos) {
                throw std::runtime_error(_("Invalid Fast Web View file path."));
            }
            return L"\"" + path.native() + L"\"";
        };
        auto command = quote(exe) + (output.empty() ? L" --check-linearization " : L" --linearize --stream-data=preserve ");
        command += quote(input);
        if (!output.empty()) command += L" " + quote(output);

        // No shell, inherited handles, workspace search path or qpdf environment overrides.
        std::array<wchar_t, MAX_PATH + 1> root;
        auto const n = GetSystemWindowsDirectoryW(root.data(), root.size());
        if (!n || n >= root.size()) return false;
        auto environment = std::wstring(L"SystemRoot=") + root.data() + L'\0';
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(), _dir.c_str(),
                            &startup, &process)) return false;
        CloseHandle(process.hThread);
        auto close = scope_exit([&] { CloseHandle(process.hProcess); });
        if (WaitForSingleObject(process.hProcess, 120000) != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5000);
            return false;
        }
        DWORD status;
        return GetExitCodeProcess(process.hProcess, &status) && status == 0; // Reject warnings as well.
    }

private:
    fs::path _dir;
    std::array<HANDLE, std::size(files)> _handles{};
};

// --check-linearization alone also succeeds on an ordinary PDF. Require the
// parameter dictionary emitted by this build, with the actual output length.
bool has_header(fs::path const &input, fs::path const &output)
{
    std::ifstream draft(input, std::ios::binary), result(output, std::ios::binary);
    std::array<char, 8> version;
    std::array<char, 128> header;
    if (!draft.read(version.data(), version.size()) || !result.read(header.data(), header.size())) return false;
    std::string_view prefix(header.data(), header.size());
    if (!prefix.starts_with("%PDF-") || !prefix.starts_with(std::string_view(version.data(), version.size()))) return false;
    constexpr std::string_view marker = " 0 obj\n<< /Linearized 1 /L ";
    auto const at = prefix.find(marker);
    if (at == prefix.npos) return false;
    prefix.remove_prefix(at + marker.size());
    std::streamoff size;
    auto const [end, error] = std::from_chars(prefix.data(), prefix.data() + prefix.size(), size);
    return error == std::errc{} && end != prefix.data() + prefix.size() && *end == ' ' &&
           size > 0 && result.seekg(0, std::ios::end).tellg() == size;
}

} // namespace
#endif

bool PdfOutput::fast_web_view_available()
{
#ifdef _WIN32
    return Helper().open();
#else
    return false;
#endif
}

void PdfOutput::optimize_for_web(std::string const &draft, std::string const &destination)
{
#ifdef _WIN32
    Helper helper;
    if (helper.open()) {
        auto const input = fs::absolute(std::u8string(draft.begin(), draft.end()));
        auto const output = fs::absolute(std::u8string(destination.begin(), destination.end()));
        if (!helper.run(input, output)) throw std::runtime_error(_("Fast Web View optimization failed."));
        if (!has_header(input, output) || !helper.run(output)) {
            throw std::runtime_error(_("The Fast Web View file did not pass verification."));
        }
        return;
    }
#endif
    throw std::runtime_error(_("Fast Web View needs the verified qpdf helper for this build."));
}

} // namespace Inkscape::Extension::Internal
