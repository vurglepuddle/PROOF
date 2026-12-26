// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_OBJECT_CLIP_TRANSFORM_H
#define INKSCAPE_OBJECT_CLIP_TRANSFORM_H

#include "object/sp-clippath.h"
#include "svg/svg.h"

namespace Inkscape {

// A clipPath is a definition, not an SPItem. Its own SVG transform is
// applied after its child transforms and before the owner's units.
inline Geom::Affine clip_transform(SPClipPath const &clip)
{
    Geom::Affine matrix;
    if (auto value = clip.getAttribute("transform"); value && sp_svg_transform_read(value, &matrix)) {
        return matrix;
    }
    return Geom::identity();
}

} // namespace Inkscape

#endif
