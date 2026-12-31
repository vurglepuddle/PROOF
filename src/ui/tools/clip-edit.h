// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_TOOLS_CLIP_EDIT_H
#define INKSCAPE_UI_TOOLS_CLIP_EDIT_H

class SPDesktop;
class SPItem;

namespace Inkscape::UI::Tools {

struct ClipEditAvailability
{
    bool outline = false;
    bool contents = false;
};

// Query without switching tools or touching the selection. The action
// checks the actual owner again when invoked.
ClipEditAvailability clip_edit_availability(SPDesktop &desktop, SPItem &owner);

} // namespace Inkscape::UI::Tools
#endif
