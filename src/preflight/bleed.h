// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_BLEED_H
#define INKSCAPE_PREFLIGHT_BLEED_H

#include <optional>
#include <2geom/forward.h>
#include <2geom/point.h>

class SPItem;

namespace Inkscape::Preflight {
struct PaintInspection;
enum class TrimEdge : unsigned;

/// For an unshared page, find a point on an open trim edge strictly inside
/// a topmost solid source fill. Supply this item's inspected fill, placement
/// and trim in document pixels. No result leaves the crossing undecided.
std::optional<Geom::Point> bleed_witness(SPItem const &item, Geom::Affine const &local_to_document_px,
                                         Geom::Rect const &trim, PaintInspection const &fill,
                                         std::optional<TrimEdge> edge = {});

} // namespace Inkscape::Preflight
#endif
