// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_ACCESSIBLE_STATUS_H
#define INKSCAPE_UI_ACCESSIBLE_STATUS_H

#include <gtkmm/widget.h>

namespace Inkscape::UI {

// Link the visible status label to its control with DESCRIBED_BY in all
// builds. The Win32 backend in GTK 4.24 can call a null function inside
// gtk_accessible_announce, even on a mapped, focused button. Keep the
// live description there and use an extra announcement on other backends.
inline void announce_status([[maybe_unused]] Gtk::Widget &widget, [[maybe_unused]] Glib::ustring const &text)
{
#if GTK_CHECK_VERSION(4, 14, 0) && !defined(_WIN32)
    if (widget.get_mapped() && !text.empty()) {
        gtk_accessible_announce(GTK_ACCESSIBLE(widget.gobj()), text.c_str(), GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
    }
#endif
}

} // namespace Inkscape::UI

#endif
