// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_STROKE_H
#define INKSCAPE_PREFLIGHT_STROKE_H

class SPShape;
namespace Geom { class Affine; }

namespace Inkscape::Preflight {

enum class StrokeKind { Absent, Hairline, Bounded, Unknown };

struct StrokeInspection {
    StrokeKind kind = StrokeKind::Unknown;
    // For a continuous stroke, bounds on its minimum regular strip width.
    // For dashes, bounds for any painted strip. Without actual on-runs only
    // the lower bound can settle a check. These are not bounds on dash length.
    double low_pt = 0;
    double high_pt = 0;
    bool dashed = false;
};

/// Source geometry only. Supply the actual shape (a clone's shadow leaf)
/// and its complete local-to-document placement, including the viewBox.
/// Caps, joins, effects, clipping and final PDF stream rounding are outside S1.
StrokeInspection inspect_stroke(SPShape const &shape, Geom::Affine const &local_to_document_px, double output_scale);

} // namespace Inkscape::Preflight
#endif
