// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_ARC_DECODE_H
#define PROOF_GK_ARC_DECODE_H
#include "det-math.h"
#include <2geom/affine.h>
#include <2geom/point.h>
#include <variant>

namespace Proof::GK {
struct ArcInput {
    Geom::Point start, end;
    double rx, ry, rotation_degrees; // SVG x-axis-rotation, before reduction.
    bool large_arc, sweep;
    Geom::Affine to_kernel;
};
struct DecodedArc {
    IPoint c,u,v; // A reflected circle has v = -J u. The sweep stays in the source frame.
    Interval theta_a,theta_b;
    bool circular = false;
    bool radii_scaled = false;
};
struct DecodedLine { IPoint start, end; };
// A monostate is an omitted SVG command. Preserve the command's source index
// at the caller even when it generates a line or emits nothing.
using DecodedSegment = std::variant<std::monostate, DecodedLine, DecodedArc>;
Result<double> numeric_floor(double max_absolute_coordinate);
Result<DecodedSegment> decode_svg_segment(ArcInput const &input, double eps);
// Strict entry point for callers that require a genuine arc.
Result<DecodedArc> decode_arc(ArcInput const &input, double eps);
Result<Interval> angle_at(DecodedArc const &arc, double lambda);
Result<Interval> parameter_at(DecodedArc const &arc, Interval theta);
Result<IPoint> point_at(DecodedArc const &arc, double lambda);
} // namespace Proof::GK
#endif
