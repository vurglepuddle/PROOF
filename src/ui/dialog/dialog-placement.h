// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PLACEMENT_H
#define INKSCAPE_UI_DIALOG_PLACEMENT_H

#include <algorithm>
#include <cstdint>
#include <optional>
#include <glibmm/keyfile.h>

namespace Gtk { class Window; }

namespace Inkscape::UI::Dialog {

/// Native desktop coordinates, independent of GTK's logical default size.
struct DialogPlacement
{
    struct Rect { int left, top, right, bottom; };
    struct Point { int x, y; };

    Point top_left;
    Point work_origin;
    int dpi;

    static bool valid_dpi(int dpi) { return dpi >= 48 && dpi <= 960; }

    static std::optional<DialogPlacement> capture(Rect frame, Rect work, int dpi)
    {
        if (!valid_dpi(dpi) ||
            std::max(frame.left, work.left) >= std::min(frame.right, work.right) ||
            std::max(frame.top, work.top) >= std::min(frame.bottom, work.bottom)) return {};
        return DialogPlacement{{frame.left, frame.top}, {work.left, work.top}, dpi};
    }

    /// Scale the offset inside this monitor's work area, never the desktop
    /// origin. Keep the title bar reachable even if the window cannot fit.
    std::optional<Point> fit(Rect frame, Rect work, int current_dpi) const
    {
        if (!valid_dpi(dpi) || !valid_dpi(current_dpi) || frame.left >= frame.right ||
            frame.top >= frame.bottom || work.left >= work.right || work.top >= work.bottom) return {};
        auto axis = [&](std::int64_t coord, std::int64_t origin, std::int64_t start, std::int64_t end,
                        std::int64_t size) {
            auto offset = (std::max<std::int64_t>(0, coord - origin) * current_dpi + dpi / 2) / dpi;
            return static_cast<int>(std::clamp(start + offset, start, std::max(start, end - size)));
        };
        return Point{axis(top_left.x, work_origin.x, work.left, work.right, std::int64_t(frame.right) - frame.left),
                     axis(top_left.y, work_origin.y, work.top, work.bottom, std::int64_t(frame.bottom) - frame.top)};
    }

    void write(Glib::KeyFile &file, Glib::ustring const &group) const
    {
        file.set_integer(group, "x", top_left.x);
        file.set_integer(group, "y", top_left.y);
        file.set_integer(group, "Win32WorkX", work_origin.x);
        file.set_integer(group, "Win32WorkY", work_origin.y);
        file.set_integer(group, "Win32Dpi", dpi);
    }

    static std::optional<DialogPlacement> read(Glib::KeyFile const &file, Glib::ustring const &group)
    {
        // Older files always wrote x=y=0 for size alone. Only an explicit
        // native DPI record makes that location a real position.
        try {
            if (!file.has_key(group, "Win32Dpi") || !file.get_boolean(group, "Position")) return {};
            auto const dpi = file.get_integer(group, "Win32Dpi");
            if (!valid_dpi(dpi)) return {};
            return DialogPlacement{{file.get_integer(group, "x"), file.get_integer(group, "y")},
                                   {file.get_integer(group, "Win32WorkX"), file.get_integer(group, "Win32WorkY")}, dpi};
        } catch (Glib::Error const &) {
            return {}; // Preserve size even if the optional placement is unreadable.
        }
    }

    static void hide(Gtk::Window &window);
#ifdef _WIN32
    static void save(Gtk::Window &window, Glib::KeyFile &file, Glib::ustring const &group);
    static void restore(Gtk::Window &window, Glib::KeyFile const &file, Glib::ustring const &group);
#else
    static void save(Gtk::Window &, Glib::KeyFile &, Glib::ustring const &) {}
    static void restore(Gtk::Window &, Glib::KeyFile const &, Glib::ustring const &) {}
#endif
};

} // namespace Inkscape::UI::Dialog

#endif
