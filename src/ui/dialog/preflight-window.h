// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PREFLIGHT_WINDOW_H
#define INKSCAPE_UI_DIALOG_PREFLIGHT_WINDOW_H

class SPDesktop;

namespace Inkscape::UI::Dialog {

/// Present the read-only print checks for this desktop's current document.
void show_preflight(SPDesktop &desktop);

} // namespace Inkscape::UI::Dialog

#endif
