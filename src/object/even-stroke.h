// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_OBJECT_EVEN_STROKE_H
#define INKSCAPE_OBJECT_EVEN_STROKE_H

#include <2geom/affine.h>

class SPItem;
class SPObject;
class SPStyle;

namespace Inkscape {
inline constexpr char EVEN_STROKE[] = "proof:even-stroke";
bool has_even_stroke(SPObject const *object);
bool shows_even_stroke(SPObject const &object);
bool uses_even_stroke(SPStyle const *style);

// Local geometry to pen coordinates. The determinant has magnitude one.
// Drawing that geometry under inverse(pen_space) * to_page leaves every
// point in place and makes the pen round. No transform is stored in XML.
Geom::Affine pen_space(Geom::Affine const &to_page);
Geom::Affine pen_space(SPItem const &item);
}

#endif
