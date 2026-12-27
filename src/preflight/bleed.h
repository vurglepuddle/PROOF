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

struct TextTrimGap {
    TrimEdge edge;
    double gap_mm; ///< Negative when the bounds extend beyond this edge.
};

/// A source-bounds advisory, independent of bleed. Both rectangles are
/// in document pixels. The nearest edge wins, starting at the top for ties.
std::optional<TextTrimGap> text_near_trim(Geom::Rect const &bounds, Geom::Rect const &trim,
                                          double output_scale, double margin_mm);

/// After testing the page axes, check the two axes of the fitted picture.
/// Uncertain geometry keeps the placement in the report.
bool misses_picture(Geom::Rect const &local_pixels, Geom::Affine const &local_to_document_px,
                    Geom::Rect const &page_part);

/// For an unshared page, find a point on an open trim edge strictly inside
/// a solid source fill with no later artwork at that point. Only plain
/// rectangles with strictly disjoint bounds can be ruled out. Supply this
/// item's inspected fill, placement and trim in document pixels. No result
/// leaves the crossing undecided.
std::optional<Geom::Point> bleed_witness(SPItem const &item, Geom::Affine const &local_to_document_px,
                                         Geom::Rect const &trim, PaintInspection const &fill,
                                         std::optional<TrimEdge> edge = {});

} // namespace Inkscape::Preflight
#endif
