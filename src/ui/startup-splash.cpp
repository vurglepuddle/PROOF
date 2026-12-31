// SPDX-License-Identifier: GPL-2.0-or-later
#include "startup-splash.h"

#ifdef _WIN32
// The editor normally hides GDI declarations to avoid name collisions. This
// isolated native-window implementation needs them and includes no editor types.
#undef NOGDI
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <future>
#include <mutex>
#include <system_error>
#include <thread>
#include <cairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <windows.h>
#undef near

namespace Inkscape::UI {

/// The monitor Windows puts the editor on. GTK leaves a new window's place to Windows
/// (CW_USEDEFAULT), and Windows takes the monitor the shell launched us from, which the
/// shell names in our startup information, else the primary one; never the pointer's.
/// The owner, 2026-10-22: the splash followed the pointer to the other screen while the
/// editor opened where they had launched it.
static HMONITOR launch_monitor()
{
    constexpr DWORD HAS_SHELL_DATA = 0x400; // STARTF_HASSHELLDATA, missing from MinGW's headers.
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    GetStartupInfoW(&startup);
    if ((startup.dwFlags & HAS_SHELL_DATA) && !(startup.dwFlags & STARTF_USESTDHANDLES)) {
        // Then hStdOutput holds the shell's monitor, not a handle.
        auto monitor = reinterpret_cast<HMONITOR>(startup.hStdOutput);
        MONITORINFO probe{sizeof(MONITORINFO)};
        if (GetMonitorInfoW(monitor, &probe)) return monitor;
    }
    return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

static std::wstring as_wide(std::string const &text)
{
    auto *wide = g_utf8_to_utf16(text.c_str(), -1, nullptr, nullptr, nullptr);
    if (!wide) return {};
    std::wstring value(reinterpret_cast<wchar_t *>(wide));
    g_free(wide);
    return value;
}

struct StartupSplash::Impl
{
    static constexpr int WIDTH = 680;
    static constexpr int HEIGHT = 440;
    static constexpr int PICTURE_HEIGHT = 384;
    static constexpr UINT UPDATE_MESSAGE = WM_APP + 1;
    static constexpr UINT FINISH = WM_APP + 2;
    static constexpr UINT_PTR DELAY = 2;
    static constexpr int OPEN_WIDTH = 564;
    static constexpr int OPEN_HEIGHT = 152;

    bool opening = false;
    bool has_editor = false;
    std::wstring title, cancel, stopping;
    HWND button = nullptr;
    HFONT heading = nullptr;
    std::atomic_bool cancelled = false;
    std::atomic_bool closing = false;

    std::atomic<HWND> window = nullptr;
    std::thread thread;
    std::mutex mutex;
    std::wstring message = L"Loading PROOF\u2026";
    cairo_surface_t *picture = nullptr; // Used only by the splash thread.
    HFONT font = nullptr;
    double scale = 1;
    unsigned tick = 0;

    explicit Impl(std::string const &path, Opening const *labels = nullptr)
    {
        HMONITOR monitor_handle = nullptr;
        if (labels) {
            opening = true;
            title = as_wide(labels->title);
            cancel = as_wide(labels->cancel);
            stopping = as_wide(labels->stopping);
            message.clear();
            if (auto editor = GetActiveWindow()) {
                has_editor = true;
                monitor_handle = MonitorFromWindow(editor, MONITOR_DEFAULTTONEAREST);
            }
        }
        std::promise<void> ready;
        auto future = ready.get_future();
        thread = std::thread([this, path, monitor_handle, ready = std::move(ready)]() mutable {
            // Decode our own PNG, without involving GTK or the document renderer.
            if (auto file = opening ? nullptr : g_fopen(path.c_str(), "rb")) {
                picture = cairo_image_surface_create_from_png_stream([](void *data, unsigned char *buffer, unsigned length) {
                    return std::fread(buffer, 1, length, static_cast<FILE *>(data)) == length
                        ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_READ_ERROR;
                }, file);
                std::fclose(file);
            }

            // Match GTK's logical size on the monitor where the editor will open.
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            MONITORINFO monitor{sizeof(MONITORINFO)};
            GetMonitorInfoW(monitor_handle ? monitor_handle : launch_monitor(), &monitor);

            auto instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW klass{sizeof(WNDCLASSEXW)};
            klass.lpfnWndProc = procedure;
            klass.hInstance = instance;
            // Windows task lists can see the splash before GTK creates the editor window.
            // Give it the same embedded icon at both shell sizes from the first frame.
            klass.hIcon = static_cast<HICON>(LoadImageW(instance, L"APPLICATION_ICON", IMAGE_ICON,
                                                       GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                                       LR_SHARED));
            klass.hIconSm = static_cast<HICON>(LoadImageW(instance, L"APPLICATION_ICON", IMAGE_ICON,
                                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                         LR_SHARED));
            klass.hCursor = LoadCursor(nullptr, opening ? IDC_ARROW : IDC_APPSTARTING);
            klass.lpszClassName = opening ? L"PROOFDocumentProgress" : L"PROOFStartupSplash";
            RegisterClassExW(&klass);

            int const w = opening ? OPEN_WIDTH : WIDTH, h = opening ? OPEN_HEIGHT : HEIGHT;
            auto hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | (opening ? 0 : WS_EX_NOACTIVATE), klass.lpszClassName,
                                       opening ? title.c_str() : L"PROOF is loading", WS_POPUP | WS_CLIPCHILDREN,
                                       monitor.rcWork.left, monitor.rcWork.top, w, h, nullptr, nullptr, instance, this);
            window.store(hwnd);
            if (hwnd) {
                scale = GetDpiForWindow(hwnd) / 96.0;
                // Keep the whole splash inside small work areas as well.
                scale = std::min({scale, (monitor.rcWork.right - monitor.rcWork.left) / double(w),
                                        (monitor.rcWork.bottom - monitor.rcWork.top) / double(h)});
                int width = px(w), height = px(h);
                font = CreateFontW(-px(opening ? 17 : 13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Segoe UI");
                if (opening) {
                    heading = CreateFontW(-px(21), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                          DEFAULT_PITCH, L"Segoe UI");
                    button = CreateWindowExW(0, L"BUTTON", cancel.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                             px(412), px(90), px(128), px(42), hwnd,
                                             reinterpret_cast<HMENU>(IDCANCEL), instance, nullptr);
                    if (button && font) SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
                }
                // A rectangular region also prevents Windows 11 from rounding the corners.
                auto region = CreateRectRgn(0, 0, width, height);
                if (!SetWindowRgn(hwnd, region, FALSE)) DeleteObject(region);
                SetWindowPos(hwnd, nullptr,
                             monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2,
                             monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2,
                             width, height, SWP_NOZORDER | SWP_NOACTIVATE);
                if (opening) {
                    // Let a quick import finish without flashing a window.
                    SetTimer(hwnd, DELAY, 400, nullptr);
                } else {
                    show(hwnd);
                }
            }
            ready.set_value(); // Never wait for the file-opening delay.

            if (hwnd) {
                MSG event;
                while (GetMessageW(&event, nullptr, 0, 0) > 0) {
                    if (opening && event.message == WM_KEYDOWN && event.wParam == VK_ESCAPE) {
                        request_stop(hwnd);
                        continue;
                    }
                    TranslateMessage(&event);
                    DispatchMessageW(&event);
                }
            }
            if (heading) DeleteObject(heading);
            if (font) DeleteObject(font);
            if (picture) cairo_surface_destroy(picture);
            UnregisterClassW(klass.lpszClassName, instance);
        });
        future.wait();
    }

    ~Impl() { finish(); }

    void finish()
    {
        closing.store(true);
        if (auto hwnd = window.load()) PostMessageW(hwnd, FINISH, 0, 0);
        if (thread.joinable()) thread.join();
    }

    static void show(HWND hwnd)
    {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
        SetTimer(hwnd, 1, 40, nullptr);
    }

    void update_title(HWND hwnd)
    {
        std::wstring caption;
        {
            std::lock_guard lock(mutex);
            caption = title + L" — " + (cancelled.load() ? stopping : message);
        }
        SetWindowTextW(hwnd, caption.c_str());
    }

    void request_stop(HWND hwnd)
    {
        cancelled.store(true);
        update_title(hwnd);
        if (button) EnableWindow(button, FALSE);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    int px(double value) const { return std::lround(value * scale); }

    void paint(HWND hwnd, HDC print_dc = nullptr)
    {
        PAINTSTRUCT paint;
        auto dc = print_dc ? print_dc : BeginPaint(hwnd, &paint);
        auto buffer = CreateCompatibleDC(dc);
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        auto bitmap = CreateCompatibleBitmap(dc, bounds.right, bounds.bottom);
        auto previous_bitmap = SelectObject(buffer, bitmap);

        auto ground = CreateSolidBrush(RGB(20, 22, 28));
        FillRect(buffer, &bounds, ground);
        DeleteObject(ground);

        if (picture && cairo_surface_status(picture) == CAIRO_STATUS_SUCCESS) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = cairo_image_surface_get_width(picture);
            info.bmiHeader.biHeight = -cairo_image_surface_get_height(picture);
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(buffer, HALFTONE);
            SetBrushOrgEx(buffer, 0, 0, nullptr);
            StretchDIBits(buffer, 0, 0, px(WIDTH), px(PICTURE_HEIGHT), 0, 0,
                          info.bmiHeader.biWidth, -info.bmiHeader.biHeight,
                          cairo_image_surface_get_data(picture), &info, DIB_RGB_COLORS, SRCCOPY);
        }

        auto previous_font = SelectObject(buffer, font ? font : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(buffer, TRANSPARENT);
        SetTextColor(buffer, RGB(242, 240, 233));
        if (opening) {
            RECT header{px(24), px(14), px(540), px(44)};
            if (heading) SelectObject(buffer, heading);
            DrawTextW(buffer, title.c_str(), -1, &header, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(buffer, font ? font : GetStockObject(DEFAULT_GUI_FONT));
        } else if (!picture || cairo_surface_status(picture) != CAIRO_STATUS_SUCCESS) {
            // A missing picture must never prevent the editor from opening.
            RECT title{px(28), px(42), px(652), px(90)};
            DrawTextW(buffer, L"PROOF", -1, &title, DT_LEFT | DT_SINGLELINE);
        }
        std::wstring current_message;
        {
            std::lock_guard lock(mutex);
            current_message = message;
        }
        RECT label = opening ? RECT{px(24), px(50), px(540), px(80)} : RECT{px(28), px(398), px(652), px(419)};
        DrawTextW(buffer, cancelled.load() ? stopping.c_str() : current_message.c_str(), -1, &label,
                  DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        RECT track = opening ? RECT{px(24), px(108), px(388), px(114)} : RECT{px(28), px(427), px(652), px(430)};
        auto muted = CreateSolidBrush(RGB(49, 52, 63));
        FillRect(buffer, &track, muted);
        DeleteObject(muted);
        // An indeterminate sweep: startup does not provide a measurable percentage.
        double phase = (tick % 75) / 74.0;
        double const length = opening ? 364 : 624;
        // Keep the whole cyan segment visible, even on the very first frame.
        double const start = opening ? (length - 112) * (1 - std::abs(2 * phase - 1))
                                     : -112 + phase * (length + 112);
        RECT bar{track.left + px(std::max(0.0, start)), track.top,
                 track.left + px(std::min(length, start + 112)), track.bottom};
        auto accent = CreateSolidBrush(opening ? RGB(0, 255, 255) : RGB(83, 120, 255));
        FillRect(buffer, &bar, accent);
        DeleteObject(accent);

        BitBlt(dc, 0, 0, bounds.right, bounds.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, previous_font);
        SelectObject(buffer, previous_bitmap);
        DeleteObject(bitmap);
        DeleteDC(buffer);
        if (!print_dc) EndPaint(hwnd, &paint);
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT event, WPARAM wparam, LPARAM lparam)
    {
        auto self = reinterpret_cast<Impl *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (event == WM_NCCREATE) {
            self = static_cast<Impl *>(reinterpret_cast<CREATESTRUCTW *>(lparam)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self) {
            switch (event) {
                case WM_PAINT: self->paint(hwnd); return 0;
                case WM_PRINTCLIENT: self->paint(hwnd, reinterpret_cast<HDC>(wparam)); return 0;
                case WM_ERASEBKGND: return 1; // Painting is double buffered.
                case WM_MOUSEACTIVATE: return self->opening ? MA_ACTIVATE : MA_NOACTIVATE;
                case WM_COMMAND:
                    if (self->opening && LOWORD(wparam) == IDCANCEL) self->request_stop(hwnd);
                    return 0;
                case WM_CLOSE:
                    if (self->opening) {
                        self->request_stop(hwnd);
                        return 0;
                    }
                    break;
                case FINISH: DestroyWindow(hwnd); return 0;
                case WM_TIMER:
                    if (self->closing.load()) {
                        DestroyWindow(hwnd);
                        return 0;
                    }
                    if (wparam == DELAY) {
                        // A slow open may outlast a switch to another program.
                        // Do not pop a new window over it. Retry when PROOF is back.
                        if (self->has_editor) {
                            DWORD process = 0;
                            GetWindowThreadProcessId(GetForegroundWindow(), &process);
                            if (process != GetCurrentProcessId()) return 0;
                        }
                        KillTimer(hwnd, DELAY);
                        if (!self->closing.load()) show(hwnd);
                        return 0;
                    }
                    ++self->tick;
                    [[fallthrough]];
                case UPDATE_MESSAGE: {
                    RECT footer{0, self->px(PICTURE_HEIGHT), self->px(WIDTH), self->px(HEIGHT)};
                    if (self->opening) {
                        if (event == UPDATE_MESSAGE) self->update_title(hwnd);
                        GetClientRect(hwnd, &footer);
                    }
                    InvalidateRect(hwnd, &footer, FALSE);
                    return 0;
                }
                case WM_DESTROY:
                    self->window.store(nullptr);
                    PostQuitMessage(0);
                    return 0;
            }
        }
        return DefWindowProcW(hwnd, event, wparam, lparam);
    }
};

StartupSplash::StartupSplash(std::string const &picture)
{
    try {
        _impl = std::make_unique<Impl>(picture);
    } catch (std::system_error const &) {
        // A failed optional UI thread must not stop startup.
    }
}

StartupSplash::StartupSplash(Opening const &labels)
{
    try {
        _impl = std::make_unique<Impl>("", &labels);
    } catch (std::system_error const &) {
        // A missing progress window must not prevent the file from opening.
    }
}

StartupSplash::~StartupSplash() = default;

bool StartupSplash::cancelled() const { return _impl && _impl->cancelled.load(); }
void StartupSplash::finish() { if (_impl) _impl->finish(); }

void StartupSplash::set_message(std::string const &message)
{
    if (!_impl) return;
    {
        std::lock_guard lock(_impl->mutex);
        _impl->message = as_wide(message);
    }
    if (auto hwnd = _impl->window.load()) PostMessageW(hwnd, Impl::UPDATE_MESSAGE, 0, 0);
}

} // namespace Inkscape::UI

#else
namespace Inkscape::UI {
struct StartupSplash::Impl {};
StartupSplash::StartupSplash(std::string const &) {}
StartupSplash::StartupSplash(Opening const &) {}
bool StartupSplash::cancelled() const { return false; }
void StartupSplash::finish() {}
StartupSplash::~StartupSplash() = default;
void StartupSplash::set_message(std::string const &) {}
} // namespace Inkscape::UI
#endif
