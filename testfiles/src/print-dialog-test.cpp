// SPDX-License-Identifier: GPL-2.0-or-later
// PROOF: File > Print opens the system dialog, and a crash can still show its window.
// The window cases need PROOF_SHOW_WINDOWS=1 and belong on an isolated desktop. No input is sent.
#include <atomic>
#include <string_view>
#include <thread>
#include <gtest/gtest.h>
#include <glibmm/main.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/window.h>

#include "document.h"
#include "inkscape.h"
#include "object/sp-root.h"
#include "preferences.h"
#include "ui/dialog/print.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOGDI // its ERROR macro hides Gtk::PrintOperation::Result::ERROR
#include <windows.h>
#endif

namespace Inkscape {
namespace {

bool windows_allowed()
{
    return !g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1");
}

void start_gtk()
{
    static bool const started = [] {
        if (!Application::exists()) Application::create(false);
        gtk_init();
        Gtk::init_gtkmm_internals();
        return true;
    }();
    (void)started;
}

// g_error() reaches the crash handler from inside g_log(). GLib ends the program at the next
// message from there unless told otherwise, whatever its level.
TEST(CrashWindow, MessagesInsideAnErrorAreNotFatal)
{
    int lines = 0;
    auto nested = [](char const *, GLogLevelFlags, char const *, gpointer data) {
        Application::allow_logging_in_crash();
        for (auto domain : {static_cast<char const *>(nullptr), "Inkscape", "Gtk", "GLib-GObject"}) {
            g_log(domain, G_LOG_LEVEL_INFO, "A line inside another");
            g_log(domain, G_LOG_LEVEL_WARNING, "A warning inside another");
            ++*static_cast<int *>(data);
        }
    };
    auto const id = g_log_set_handler("ProofCrash", G_LOG_LEVEL_MESSAGE, nested, &lines);
    g_log("ProofCrash", G_LOG_LEVEL_MESSAGE, "The outer line");
    g_log_remove_handler("ProofCrash", id);
    EXPECT_EQ(lines, 4);
}

#ifdef _WIN32
TEST(PrintDialog, OpensAndCancels)
{
    if (!windows_allowed()) GTEST_SKIP() << "Needs an isolated desktop";
    start_gtk();
    auto restore = Preferences::get()->temporaryPreferences();
    // An old profile's bitmap choice must not matter: there is no tab to change it.
    Preferences::get()->setBool("/dialogs/printing/asbitmap", true);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='210mm' height='297mm' viewBox='0 0 210 297'>"
        "<rect width='50' height='50' fill='#00aaff'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Gtk::Window parent;
    parent.set_default_size(300, 200);
    parent.present();

    // The dialog runs its own loop. Watch for it from outside, then press its Cancel.
    std::atomic<bool> seen = false, stop = false;
    auto const ui = GetCurrentThreadId();
    std::thread watcher([&] {
        for (int i = 0; i < 300 && !stop; ++i, Sleep(100)) {
            HWND found = nullptr;
            EnumThreadWindows(ui, [](HWND window, LPARAM out) -> BOOL {
                wchar_t name[16] = {};
                GetClassNameW(window, name, 16);
                if (std::wstring_view(name) != L"#32770" || !IsWindowVisible(window)) return TRUE;
                *reinterpret_cast<HWND *>(out) = window;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&found));
            if (!found) continue;
            seen = true;
            PostMessageW(found, WM_COMMAND, IDCANCEL, 0);
            Sleep(400);
        }
    });
    UI::Dialog::Print print(doc.get(), doc->getRoot());
    auto const result = print.run(Gtk::PrintOperation::Action::PRINT_DIALOG, parent);
    stop = true;
    watcher.join();
    EXPECT_TRUE(seen);
    EXPECT_EQ(result, Gtk::PrintOperation::Result::CANCEL);
    parent.close();
}
#endif

// Last: the handler puts the default signal handlers back and shuts the event log down.
TEST(PrintDialogZ, AnErrorShowsTheCrashWindow)
{
    if (!windows_allowed()) GTEST_SKIP() << "Needs an isolated desktop";
    start_gtk();
    INKSCAPE.use_gui(true);
    bool seen = false;
    auto closing = Glib::signal_timeout().connect([&] {
        for (auto window : Gtk::Window::list_toplevels()) {
            if (window->get_visible()) {
                seen = true;
                window->close();
                return false;
            }
        }
        return true;
    }, 100);
    auto const id = g_log_set_handler("ProofCrash", G_LOG_LEVEL_MESSAGE,
        [](char const *, GLogLevelFlags, char const *, gpointer) { Application::crash_handler(0); }, nullptr);
    g_log("ProofCrash", G_LOG_LEVEL_MESSAGE, "As g_error() does");
    g_log_remove_handler("ProofCrash", id);
    closing.disconnect();
    EXPECT_TRUE(seen);
}

} // namespace
} // namespace Inkscape
