// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PREFLIGHT_WINDOW_H
#define INKSCAPE_UI_DIALOG_PREFLIGHT_WINDOW_H

#include <2geom/rect.h>

class SPDesktop;
class SPItem;

namespace Inkscape::UI::Dialog {

/// Present the read-only print checks for this desktop's current document.
void show_preflight(SPDesktop &desktop);

namespace details {
/// Desktop coordinates for navigation only. A cue surrounds the original
/// target, independent of padding used to fit the view.
struct PreflightFocus {
    Geom::OptRect view;
    Geom::OptRect cue;
};
PreflightFocus preflight_focus(SPItem const &item);
} // namespace details

} // namespace Inkscape::UI::Dialog

#endif
