// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: where a drawing inside the drawing (an <svg> element in another) stands.
 */
#ifndef PROOF_NESTED_ROOT_H
#define PROOF_NESTED_ROOT_H

#include "sp-root.h"

/**
 * From an item's coordinates to those of what it is in: its transform. A drawing inside the
 * drawing has its place, size and view box there instead, as in SPItem::i2doc_affine().
 */
inline Geom::Affine to_parent(SPItem const &item)
{
    auto const *root = cast<SPRoot>(&item);
    return root && root->parent ? root->c2p : item.transform;
}

/// The viewport of a nested SVG in the containing coordinate system.
/// No rectangle means overflow is visible. A zero dimension hides everything.
Geom::OptRect nested_viewport(SPItem const &item);

#endif // PROOF_NESTED_ROOT_H
