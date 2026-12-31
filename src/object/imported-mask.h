// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_OBJECT_IMPORTED_MASK_H
#define INKSCAPE_OBJECT_IMPORTED_MASK_H

class SPGroup;
class SPMask;

namespace Inkscape {

// Only an imported Clip-off mask with its original generated background
// can follow a growing path. Ordinary SVG mask extents are intentional.
void grow_imported_mask(SPMask &mask, SPGroup const &owner);

} // namespace Inkscape
#endif
