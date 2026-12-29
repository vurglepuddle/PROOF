// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <2geom/path.h>

namespace Inkscape {

// SVG closes each subpath separately for fill. One straight segment doubles
// back on itself. An axis-aligned line has no area however many nodes it has.
// Never test signed area here. The lobes of a figure eight can cancel.
inline bool can_fill_subpath(Geom::Path const &path)
{
    if (!path.size_open() || (path.size_open() == 1 && path.front().isLineSegment())) return false;
    auto const box = path.boundsFast();
    return !box || (box->width() != 0 && box->height() != 0);
}

} // namespace Inkscape
