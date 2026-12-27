// SPDX-License-Identifier: GPL-2.0-or-later

#include "dialog-manager.h"

#include <filesystem>
#include <glibmm/fileutils.h>
#include <glibmm/miscutils.h>

namespace filesystem = std::filesystem;

#include "io/resource.h"
#include "dialog-container.h"
#include "dialog-placement.h"
#include "dialog-window.h"
#include "enums.h"
#include "preferences.h"

#ifdef _WIN32
#include <gdk/win32/gdkwin32.h>
#endif

namespace Inkscape::UI::Dialog {

void DialogPlacement::hide(Gtk::Window &window)
{
    // GTK can discard the native position on unmap. Queue the latest
    // frame for the next map, independently of the saved layout on disk.
#ifdef _WIN32
    auto file = Glib::KeyFile::create();
    file->set_boolean("Window0", "Position", true);
    save(window, *file, "Window0");
    window.set_visible(false);
    restore(window, *file, "Window0");
#else
    window.set_visible(false);
#endif
}

#ifdef _WIN32
namespace {

HWND visible_dialog(Gtk::Window &window)
{
    if (!window.get_mapped() || !window.is_visible() || window.is_maximized() || window.is_fullscreen()) return nullptr;
    auto surface = window.get_surface();
    if (!surface || !GDK_IS_WIN32_SURFACE(surface->gobj())) return nullptr;
    auto handle = gdk_win32_surface_get_handle(surface->gobj());
    return handle && IsWindowVisible(handle) && !IsIconic(handle) && !IsZoomed(handle) ? handle : nullptr;
}

DialogPlacement::Rect native_rect(RECT const &rect)
{
    return {rect.left, rect.top, rect.right, rect.bottom};
}

} // namespace

void DialogPlacement::save(Gtk::Window &window, Glib::KeyFile &file, Glib::ustring const &group)
{
    auto handle = visible_dialog(window);
    if (!handle) return;
    auto monitor = MonitorFromWindow(handle, MONITOR_DEFAULTTONULL);
    MONITORINFO info{sizeof(MONITORINFO)};
    RECT frame;
    if (!monitor || !GetMonitorInfoW(monitor, &info) || !GetWindowRect(handle, &frame)) return;
    if (auto placement = capture(native_rect(frame), native_rect(info.rcWork), GetDpiForWindow(handle))) {
        placement->write(file, group);
    }
}

void DialogPlacement::restore(Gtk::Window &window, Glib::KeyFile const &file, Glib::ustring const &group)
{
    auto placement = read(file, group);
    if (!placement) return;

    // The first mapped frame has the actual native size, including the
    // title bar. Run once only, so an F12 hide/show cannot undo a later drag.
    window.add_tick_callback([&window, saved = *placement](Glib::RefPtr<Gdk::FrameClock> const &) {
        auto handle = visible_dialog(window);
        if (!handle) return false;
        auto monitor = MonitorFromPoint({saved.work_origin.x, saved.work_origin.y}, MONITOR_DEFAULTTONULL);
        MONITORINFO info{sizeof(MONITORINFO)};
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return false; // Display gone. Keep Windows' placement.

        // Moving between monitors can change the DPI and frame size.
        // Re-read both after the move, without resizing or stealing focus.
        for (int pass = 0; pass < 2; ++pass) {
            RECT frame;
            if (!GetWindowRect(handle, &frame)) break;
            bool const on_target = MonitorFromWindow(handle, MONITOR_DEFAULTTONULL) == monitor;
            if (pass && !on_target) break;
            int const dpi = on_target ? static_cast<int>(GetDpiForWindow(handle)) : saved.dpi;
            auto point = saved.fit(native_rect(frame), native_rect(info.rcWork), dpi);
            if (!point || (point->x == frame.left && point->y == frame.top)) break;
            if (!SetWindowPos(handle, nullptr, point->x, point->y, 0, 0,
                              SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE) || on_target) break;
        }
        return false;
    });
}
#endif

std::optional<window_position_t> dm_get_window_position(Gtk::Window &window)
{
    std::optional<window_position_t> position = std::nullopt;

    int width, height;
    window.get_default_size(width, height);

    if (width > 0 && height > 0) {
        // DialogPlacement records native coordinates separately when available.
        position = window_position_t{0, 0, width, height};
    }

    return position;
}

void dm_restore_window_position(Gtk::Window &window, const window_position_t &position)
{
    // note: Gtk window methods are recommended over low-level Gdk ones to resize and position window
    window.set_default_size(position.width, position.height);
}

DialogManager::~DialogManager() = default;

DialogManager &DialogManager::singleton()
{
    static DialogManager dm;
    return dm;
}

// store complete dialog window state (including its container state)
void DialogManager::store_state(DialogWindow &wnd)
{
    if (auto pos = dm_get_window_position(wnd)) {
        if (auto container = wnd.get_container()) {
            auto state = container->get_container_state(&*pos);
            DialogPlacement::save(wnd, *state, "Window0");
            for (auto const &[name, dialog] : container->get_dialogs()) {
                _floating_dialogs[name] = state;
            }
        }
    }
}

bool DialogManager::should_open_floating(const Glib::ustring& dialog_type)
{
    return _floating_dialogs.count(dialog_type) > 0;
}

void DialogManager::set_floating_dialog_visibility(DialogWindow* wnd, bool show) {
    if (!wnd) return;

    if (show) {
        if (wnd->is_visible()) return;

        // wnd->present(); - not sure which one is better, show or present...
        wnd->set_visible(true);
        _hidden_dlg_windows.erase(wnd);
        // re-add it to application; hiding removed it
        if (auto app = InkscapeApplication::instance()) {
            app->gtk_app()->add_window(*wnd);
        }
    }
    else {
        if (!wnd->is_visible()) return;

        _hidden_dlg_windows.insert(wnd);
        DialogPlacement::hide(*wnd);
    }
}

std::vector<DialogWindow*> DialogManager::get_all_floating_dialog_windows() {
    std::vector<Gtk::Window*> windows = InkscapeApplication::instance()->gtk_app()->get_windows();

    std::vector<DialogWindow*> result(_hidden_dlg_windows.begin(), _hidden_dlg_windows.end());
    for (auto wnd : windows) {
        if (auto dlg_wnd = dynamic_cast<DialogWindow*>(wnd)) {
            result.push_back(dlg_wnd);
        }
    }

    return result;
}

DialogWindow* DialogManager::find_floating_dialog_window(const Glib::ustring& dialog_type) {
    auto windows = get_all_floating_dialog_windows();

    for (auto dlg_wnd : windows) {
        if (auto container = dlg_wnd->get_container()) {
            if (container->get_dialog(dialog_type)) {
                return dlg_wnd;
            }
        }
    }

    return nullptr;
}

DialogBase *DialogManager::find_floating_dialog(const Glib::ustring& dialog_type)
{
    auto windows = get_all_floating_dialog_windows();

    for (auto dlg_wnd : windows) {
        if (auto container = dlg_wnd->get_container()) {
            if (auto dlg = container->get_dialog(dialog_type)) {
                return dlg;
            }
        }
    }

    return nullptr;
}

std::shared_ptr<Glib::KeyFile> DialogManager::find_dialog_state(const Glib::ustring& dialog_type)
{
    auto it = _floating_dialogs.find(dialog_type);
    if (it != _floating_dialogs.end()) {
        return it->second;
    }
    return nullptr;
}

const char dialogs_state[] = "dialogs-state-ex.ini";
const char save_dialog_position[] = "/options/savedialogposition/value";
const char transient_group[] = "transient";

// list of dialogs sharing the same state
std::vector<Glib::ustring> DialogManager::count_dialogs(const Glib::KeyFile *state) const
{
    std::vector<Glib::ustring> dialogs;
    if (!state) return dialogs;

    for (auto dlg : _floating_dialogs) {
        if (dlg.second.get() == state) {
            dialogs.emplace_back(dlg.first);
        }
    }
    return dialogs;
}

void DialogManager::save_dialogs_state(DialogContainer *docking_container)
{
    if (!docking_container) return;

    // check if we want to save the state
    Inkscape::Preferences *prefs = Inkscape::Preferences::get();
    int save_state = prefs->getInt(save_dialog_position, PREFS_DIALOGS_STATE_SAVE);
    if (save_state == PREFS_DIALOGS_STATE_NONE) return;

    // save state of docked dialogs and currently open floating ones
    auto keyfile = docking_container->save_container_state();

    // save transient state of floating dialogs that user might have opened interacting with the app
    int idx = 1;
    for (auto dlg : _floating_dialogs) {
        auto state = dlg.second.get();
        auto&& type = dlg.first;
        auto index = std::to_string(idx++);
        // state may be empty; all that means it that dialog hasn't been opened yet,
        // but when it is, then it should be open in a floating state
        keyfile->set_string(transient_group, "state" + index, state ? state->to_data() : "");
        auto dialogs = count_dialogs(state);
        if (!state) {
            dialogs.emplace_back(type);
        }
        keyfile->set_string_list(transient_group, "dialogs" + index, dialogs);
    }
    keyfile->set_integer(transient_group, "count", _floating_dialogs.size());

    std::string filename = Glib::build_filename(Inkscape::IO::Resource::profile_path(), dialogs_state);
    try {
        keyfile->save_to_file(filename);
    } catch (Glib::FileError const &error) {
        std::cerr << G_STRFUNC << ": " << error.what() << std::endl;
    }
}

// load transient dialog state - it includes state of floating dialogs that may or may not be open
void DialogManager::load_transient_state(Glib::KeyFile *file)
{
    int count = file->get_integer(transient_group, "count");
    for (int i = 0; i < count; ++i) {
        auto index = std::to_string(i + 1);
        auto dialogs = file->get_string_list(transient_group, "dialogs" + index);
        std::erase(dialogs, "Export");
        if (dialogs.empty()) continue;
        auto state = file->get_string(transient_group, "state" + index);

        auto keyfile = Glib::KeyFile::create();
        if (!state.empty()) {
            keyfile->load_from_data(state);
        }
        for (auto type : dialogs) {
            _floating_dialogs[type] = keyfile;
        }
    }
}

bool file_exists(const std::string& filepath) {
#ifdef G_OS_WIN32
    bool exists = filesystem::exists(filesystem::u8path(filepath));
#else
    bool exists = filesystem::exists(filesystem::path(filepath));
#endif
    return exists;
}

// restore state of dialogs; populate docking container and open visible floating dialogs
void DialogManager::restore_dialogs_state(DialogContainer *docking_container, bool include_floating)
{
    if (!docking_container) return;

    Inkscape::Preferences *prefs = Inkscape::Preferences::get();
    int save_state = prefs->getInt(save_dialog_position, PREFS_DIALOGS_STATE_SAVE);
    if (save_state == PREFS_DIALOGS_STATE_NONE) return;

    try {
        auto keyfile = Glib::KeyFile::create();
        std::string filename = Glib::build_filename(Inkscape::IO::Resource::profile_path(), dialogs_state);

        bool exists = file_exists(filename);

        if (exists && keyfile->load_from_file(filename)) {
            // restore visible dialogs first; that state is up-to-date
            docking_container->load_container_state(keyfile.get(), include_floating);

            // then load transient data too; it may be older than above
            if (include_floating) {
                try {
                    load_transient_state(keyfile.get());
                } catch (Glib::Error const &error) {
                    std::cerr << G_STRFUNC << ": transient state not loaded - " << error.what() << std::endl;
                }
            }
        }
        else {
            // state not available or not valid; prepare defaults
            dialog_defaults(docking_container);
        }
    } catch (Glib::Error const &error) {
        std::cerr << G_STRFUNC << ": dialogs state not loaded - " << error.what() << std::endl;
    }
}

void DialogManager::remove_dialog_floating_state(const Glib::ustring& dialog_type) {
    auto it = _floating_dialogs.find(dialog_type);
    if (it != _floating_dialogs.end()) {
        _floating_dialogs.erase(it);
    }
}

// apply defaults when dialog state cannot be loaded / doesn't exist:
// here we load defaults from dedicated ini file
void DialogManager::dialog_defaults(DialogContainer* docking_container) {
    auto keyfile = Glib::KeyFile::create();
    // default/initial state used when running Inkscape for the first time
    std::string filename = Inkscape::IO::Resource::get_filename(Inkscape::IO::Resource::UIS, "default-dialog-state.ini");

    bool exists = file_exists(filename);

    if (exists && keyfile->load_from_file(filename)) {
        // populate info about floating dialogs, so when users try opening them,
        // they will pop up in a window, not docked
        load_transient_state(keyfile.get());
        // create docked dialogs only, if any
        docking_container->load_container_state(keyfile.get(), false);
    }
    else {
        g_warning("Cannot load default dialog state %s", filename.c_str());
    }
}

} // namespace Inkscape::UI::Dialog

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :
