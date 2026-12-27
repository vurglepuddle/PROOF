// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_OBJECT_CLIP_ACTIONS_H
#define INKSCAPE_OBJECT_CLIP_ACTIONS_H

namespace Inkscape {
class ObjectSet;

// Only the ordinary Set Clip and Release Clip commands discard paint.
// Internal clip operations use ObjectSet::setMask / unsetMask directly.
namespace ClipActions {
void set(ObjectSet &selection, bool remove_original);
void release(ObjectSet &selection, bool remove_original);
void release_mask(ObjectSet &selection, bool remove_original);
} // namespace ClipActions
} // namespace Inkscape

#endif
