// SPDX-License-Identifier: GPL-2.0-or-later
#include "window.h"
#include "preferences.h"
#include "ui/util.h"

#include <gtkmm/cssprovider.h>
#include <gtkmm/styleprovider.h>
#ifdef _WIN32
#include <gdk/win32/gdkwin32.h>
#endif

namespace Inkscape::UI::Dialog::ExportPlanning {

namespace {
// Scoped to this window. Both check states reserve the same border width.
constexpr char css[] = R"css(
.proof-export, .proof-export * {
    font-size: 16px;
    border-radius: 0;
}
.proof-export .note, .proof-export .note *, .proof-export .file-line *,
.proof-export .export-card .alert {
    font-size: 14px;
}
.proof-export .heading {
    font-size: 18px;
    font-weight: 600;
}
.proof-export .tile-title, .proof-export .tab, .proof-export .primary { font-weight: 600; }
.proof-export button, .proof-export entry, .proof-export spinbutton {
    min-width: 22px;
    min-height: 38px;
    padding: 0 8px;
    border: 1px solid;
    background-image: none;
    box-shadow: none;
}
.proof-export spinbutton button { min-width: 14px; padding: 0 2px; border: none; }
.proof-export spinbutton entry, .proof-export combobox button { padding: 0 5px; }
.proof-export check { min-width: 20px; min-height: 20px; border-radius: 0; }
.proof-export .tab { padding: 0 15px; min-height: 42px; }
.proof-export .primary { min-height: 46px; min-width: 172px; }
.proof-export .format-row { padding: 10px; }
.proof-export .format-row entry { padding: 0 4px; }
.proof-export .export-files { border: 1px solid; }
.proof-export .file-line { min-height: 32px; padding: 0 8px; }
.proof-export .tile-grid, .proof-export .tile-grid child,
.proof-export .export-files row { background: transparent; padding: 0; margin: 0; }
.proof-export .tile-grid child { padding: 0 14px 14px 0; }
.proof-export scrolledwindow undershoot { background: transparent; box-shadow: none; }
.proof-export button.export-card { border: 3px solid; padding: 6px; }
.proof-export :focus-visible, .proof-export entry:focus-within,
.proof-export .export-files row:focus-visible {
    outline: 2px solid white;
    outline-offset: -4px;
    box-shadow: inset 0 0 0 5px black;
}
.proof-export.dark, .proof-export.dark .format-row { background: #2b2b2b; color: #f4f4f4; }
.proof-export.dark .controls { background: #353535; }
.proof-export.dark scrollbar, .proof-export.dark scrollbar trough {
    background: #202020; border-color: #505050;
}
.proof-export.dark scrollbar slider { background: #aaa; border-color: #202020; }
.proof-export.dark scrollbar slider:hover { background: #ddd; }
.proof-export.dark headerbar, .proof-export.dark .export-footer, .proof-export.dark .export-files,
.proof-export.dark entry, .proof-export.dark spinbutton, .proof-export.dark combobox button {
    color: #f4f4f4; background: #1c1c1c; border-color: #999999;
}
.proof-export.dark button { color: #f4f4f4; background: #3b3b3b; border-color: #999999; }
.proof-export.dark .export-picture { background: #202020; }
.proof-export.dark check:not(:checked) { background: #202020; border: 2px solid #cccccc; box-shadow: none; }
.proof-export.dark check:checked { border-width: 2px; }
.proof-export.dark .alert { color: #ffcf33; font-weight: 600; }
.proof-export.dark placeholder { color: #bfbfbf; }
.proof-export.dark button:hover { background: #454545; }
.proof-export.light, .proof-export.light .format-row { background: #f4f4f4; color: #191919; }
.proof-export.light .controls { background: #e6e6e6; }
.proof-export.light headerbar, .proof-export.light .export-footer, .proof-export.light .export-files,
.proof-export.light entry, .proof-export.light spinbutton, .proof-export.light combobox button,
.proof-export.light button { background: white; color: #191919; border-color: #686868; }
.proof-export.light .export-picture { background: #dddddd; }
.proof-export.light .alert { color: #803600; font-weight: 600; }
.proof-export.light placeholder { color: #505050; }
.proof-export entry.placeholder text, .proof-export entry text placeholder { opacity: 1; }
.proof-export.light check:not(:checked) { background: white; border: 2px solid #686868; }
.proof-export.light check:checked { border-width: 2px; }
.proof-export.light button:hover { background: #cccccc; }
.proof-export.dark button.export-card:checked { border-color: #00ffff; }
.proof-export.light button.export-card:checked { border-color: #006666; box-shadow: inset 0 0 0 2px #00ffff; }
.proof-export button.tab:checked, .proof-export.dark button.primary, .proof-export.light button.primary,
.proof-export check:checked {
    background: #00ffff;
    color: #000000;
    border-color: #006666;
}
.proof-export button.primary:disabled { opacity: .6; }
.proof-export button.export-card:focus-visible, .proof-export button.primary:focus-visible,
.proof-export button.tab:focus-visible, .proof-export.light button.export-card:checked:focus-visible {
    outline: 2px solid white; outline-offset: -5px; box-shadow: inset 0 0 0 6px black;
}
)css";
}

void set_theme(Gtk::Window &window, bool dark)
{
    static auto const provider = [&] {
        auto p = Gtk::CssProvider::create();
        p->load_from_string(css);
        gtk_style_context_add_provider_for_display(window.get_display()->gobj(), GTK_STYLE_PROVIDER(p->gobj()),
                                                   GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
        return p;
    }();
    window.add_css_class("proof-export");
    window.remove_css_class(dark ? "light" : "dark");
    window.add_css_class(dark ? "dark" : "light");
    if (auto surface = window.get_surface()) set_dark_titlebar(surface, dark);
}

void restore_position(Gtk::Window &window)
{
#ifdef _WIN32
    auto prefs = Preferences::get();
    if (!window.get_surface() || !prefs->getBool("/dialogs/export-window/placed", false)) return;
    auto handle = (HWND)gdk_win32_surface_get_handle(window.get_surface()->gobj());
    if (!handle) return;
    POINT pos{prefs->getInt("/dialogs/export-window/x"), prefs->getInt("/dialogs/export-window/y")};
    if (MonitorFromPoint(pos, MONITOR_DEFAULTTONULL)) {
        SetWindowPos(handle, nullptr, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
}

void save_position(Gtk::Window &window)
{
    if (window.is_maximized()) return;
    auto prefs = Preferences::get();
    int width, height;
    window.get_default_size(width, height);
    if (width <= 0 || height <= 0) return;
    prefs->setInt("/dialogs/export-window/width", width);
    prefs->setInt("/dialogs/export-window/height", height);
#ifdef _WIN32
    if (!window.get_surface()) return;
    auto handle = (HWND)gdk_win32_surface_get_handle(window.get_surface()->gobj());
    RECT r;
    if (!handle || IsIconic(handle) || !GetWindowRect(handle, &r)) return;
    prefs->setInt("/dialogs/export-window/x", r.left);
    prefs->setInt("/dialogs/export-window/y", r.top);
    prefs->setBool("/dialogs/export-window/placed", true);
#endif
}

} // namespace Inkscape::UI::Dialog::ExportPlanning
