// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_WIDGET_CREATION_PAINT_H
#define INKSCAPE_UI_WIDGET_CREATION_PAINT_H

class SPDesktop;
class SPGradient;
class SPItem;

namespace Inkscape::UI::Widget {

// A paint server can only be placed once a new shape has real bounds.
// Call between finishing its geometry and committing the creation.
void apply_creation_paints(SPDesktop *desktop, SPItem *item, char const *tool_path);
bool set_creation_gradient(SPDesktop *desktop, bool fill, SPGradient *vector, bool radial);
bool set_creation_mesh(SPDesktop *desktop, bool fill, SPGradient *mesh);

} // namespace Inkscape::UI::Widget
#endif
