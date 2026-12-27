// SPDX-License-Identifier: GPL-2.0-or-later
// PROOF: File > Print opens the system dialog, a crash can still show its window, and Export can be
// reached from Properties.
// The window cases need PROOF_SHOW_WINDOWS=1 and belong on an isolated desktop. No input is sent.
#include <atomic>
#include <memory>
#include <string_view>
#include <thread>
#include <gtest/gtest.h>
#include <glib/gstdio.h>
#include <glibmm/main.h>
#include <glibmm/miscutils.h>
#include <gtkmm/application.h>
#include <gtkmm/button.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/window.h>
#include <sigc++/scoped_connection.h>

#include "desktop.h"
#include "document.h"
#include "extension/init.h"
#include "inkscape.h"
#include "object/sp-item.h"
#include "object/sp-namedview.h"
#include "object/sp-root.h"
#include "preferences.h"
#include "selection.h"
#include "ui/dialog/object-attributes.h"
#include "ui/dialog/print.h"
#include "ui/util.h"
#include "ui/widget/gtk-registry.h"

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

// The success path would open a file manager window, so only the refusals are checked here.
TEST(OpenFolder, RefusesFilesAndMissingFolders)
{
    auto *folder = g_dir_make_tmp("proof-folder-XXXXXX", nullptr);
    ASSERT_TRUE(folder);
    auto const file = Glib::build_filename(folder, "program.cmd");
    ASSERT_TRUE(g_file_set_contents(file.c_str(), "exit 1", -1, nullptr));
    EXPECT_FALSE(UI::open_folder(file));
    EXPECT_FALSE(UI::open_folder(Glib::build_filename(folder, "missing")));
    EXPECT_FALSE(UI::open_folder(""));
    g_remove(file.c_str());
    g_rmdir(folder);
    g_free(folder);
}

TEST(PropertiesExport, TheButtonOpensTheExportWindow)
{
    if (!windows_allowed()) GTEST_SKIP() << "Needs an isolated desktop";
    start_gtk();
    Extension::init();
    UI::Widget::register_all();
    Gtk::Application::wrap_in_search_entry2(); // as the editor does
    // Shortcuts are read by the application. It isn't registered, so nothing else sees it.
    auto app = Gtk::Application::create("org.inkscape.proof.test", Gio::Application::Flags::NON_UNIQUE);
    g_application_set_default(G_APPLICATION(app->gobj()));
    Preferences::get()->setString("/options/kbshortcuts/shortcutfile",
                                  INKSCAPE_TESTS_DIR "/../share/keys/adobe-illustrator-cc2024.xml");
    auto css = gtk_css_provider_new();
    gtk_css_provider_load_from_path(css, INKSCAPE_TESTS_DIR "/../share/ui/workspace.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()),
                                   INKSCAPE_TESTS_DIR "/../share/icons");
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='80'><rect id='r' width='20' height='20'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto desktop = std::make_unique<SPDesktop>(doc->getNamedView());
    INKSCAPE.add_desktop(desktop.get());
    // The panel builds its other pages at low priority while idle, and those need the whole application.
    // An idle source above them that never ends holds them back.
    auto settle = [] {
        sigc::scoped_connection const hold = Glib::signal_idle().connect([] { return true; });
        for (auto const end = g_get_monotonic_time() + 400000; g_get_monotonic_time() < end;) {
            Glib::MainContext::get_default()->iteration(false);
        }
    };
    auto count = [] {
        int n = 0;
        for (auto window : Gtk::Window::list_toplevels()) {
            n += window->get_visible() && window->get_title().find("Export") != Glib::ustring::npos;
        }
        return n;
    };
    {
        Gtk::Window host;
        UI::Dialog::ObjectAttributes panel;
        host.set_child(panel);
        host.set_default_size(320, 420);
        panel.setDesktop(desktop.get());
        host.present();
        auto button = dynamic_cast<Gtk::Button *>(UI::find_widget_by_name(panel, "properties-export", false));
        ASSERT_TRUE(button);
        EXPECT_TRUE(button->get_tooltip_text().raw().ends_with("(Ctrl+Alt+E)")) << button->get_tooltip_text();
        settle();
        EXPECT_GE(button->get_height(), 34);
        if (auto path = g_getenv("PROOF_PANEL_PNG")) {
            auto paintable = gtk_widget_paintable_new(GTK_WIDGET(panel.gobj()));
            auto snapshot = gtk_snapshot_new();
            gdk_paintable_snapshot(paintable, snapshot, panel.get_width(), panel.get_height());
            if (auto node = gtk_snapshot_free_to_node(snapshot)) {
                auto texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(host.gobj())), node, nullptr);
                EXPECT_TRUE(gdk_texture_save_to_png(texture, path));
                g_object_unref(texture);
                gsk_render_node_unref(node);
            }
            g_object_unref(paintable);
        }
        EXPECT_EQ(count(), 0);
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(button->gobj())));
        settle(); // GTK shows the button pressed for a moment before it clicks.
        EXPECT_EQ(count(), 1);
        for (auto window : Gtk::Window::list_toplevels()) {
            if (window != &host) window->close();
        }
        settle();
        // Something selected: the panel shows that object instead.
        desktop->getSelection()->set(cast<SPItem>(doc->getObjectById("r")));
        settle();
        EXPECT_FALSE(UI::find_widget_by_name(panel, "properties-export", true));
        desktop->getSelection()->clear();
        panel.setDesktop(nullptr);
        host.unset_child();
        host.close();
    }
    INKSCAPE.remove_desktop(desktop.get());
    g_application_set_default(nullptr);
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
