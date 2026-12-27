// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_ARRANGE_TOOLS_H
#define INKSCAPE_UI_DIALOG_ARRANGE_TOOLS_H

namespace Gtk { class Root; }

namespace Inkscape::UI::Dialog {

/// Open the tool order editor as a transient of Preferences.
void show_arrange_tools(Gtk::Root *parent);

} // namespace Inkscape::UI::Dialog

#endif
