// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_OBJECT_EVEN_STROKE_H
#define INKSCAPE_OBJECT_EVEN_STROKE_H

#include <2geom/affine.h>

class SPItem;
class SPObject;
class SPStyle;

namespace Inkscape {
// On a shape or type: its pen is even on the page. On a clone: so is every
// pen it shows, and each is STROKE_SCALE times as wide as the clone's frame
// alone would make it. The original is never changed for a clone's sake.
inline constexpr char EVEN_STROKE[] = "proof:even-stroke";
inline constexpr char STROKE_SCALE[] = "proof:stroke-scale";
bool has_even_stroke(SPObject const *object);
// The clone's own factor, and that of all the clones an object is shown through.
double clone_stroke_scale(SPObject const &clone);
double stroke_scale(SPObject const *object);
bool shows_even_stroke(SPObject const &object);
bool uses_even_stroke(SPStyle const *style);

// Local geometry to pen coordinates. The determinant has magnitude one.
// Drawing that geometry under inverse(pen_space) * to_page leaves every
// point in place and makes the pen round. No transform is stored in XML.
Geom::Affine pen_space(Geom::Affine const &to_page);
// The same for an item as it is shown, divided by the scale of its clones:
// a width drawn in these coordinates comes out as wide as it should.
Geom::Affine pen_space(SPItem const &item);
}

#endif
