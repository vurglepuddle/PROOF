// SPDX-License-Identifier: GPL-2.0-or-later
#include "stroke.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <2geom/affine.h>
#include <2geom/bezier-curve.h>
#include <2geom/elliptical-arc.h>
#include <boost/numeric/interval.hpp>

#include "object/even-stroke.h"
#include "object/sp-shape.h"
#include "style.h"

namespace Inkscape::Preflight {
namespace {

// Enclose the arithmetic on the supplied document coordinates. In particular
// a nearly singular determinant must not turn into an invented thin line.
using Range = boost::numeric::interval<double>;

struct Direction {
    Range x, y;

    Range length() const { return sqrt(square(x) + square(y)); }
};

struct Linear {
    Range a, b, c, d;
    Range det() const { return a * d - b * c; }
    Direction apply(Direction const &v) const { return {a * v.x + c * v.y, b * v.x + d * v.y}; }

    // Half the sum of the conformal and anticonformal lengths. Obtain the
    // minor stretch from the determinant to avoid subtracting near equals.
    Range major() const { return (Direction{a + d, b - c}.length() + Direction{a - d, b + c}.length()) / 2.; }
};

Linear linear(Geom::Affine const &m)
{
    return {m[0], m[1], m[2], m[3]};
}

bool finite(Geom::Affine const &m)
{
    for (unsigned i = 0; i < 6; ++i) {
        if (!std::isfinite(m[i])) return false;
    }
    return true;
}

StrokeInspection measure(Geom::PathVector const &paths, Linear const &world, Linear const &pen,
                         double width, double output_scale, bool dashed)
{
    auto const det = pen.det();
    if (!(abs(det).lower() > 0 && abs(world.det()).lower() > 0)) return {};

    // The path is mapped into pen space first. L = inverse(pen) * world
    // then places that round pen. The pen already includes clone overrides.
    Linear const map{(pen.d * world.a - pen.b * world.c) / det, (pen.d * world.b - pen.b * world.d) / det,
                     (pen.a * world.c - pen.c * world.a) / det, (pen.a * world.d - pen.c * world.b) / det};
    auto const points = Range(width) * output_scale * .75; // 72 pt / 96 document pixels
    auto const area = points * abs(world.det() / det);
    auto const major = map.major();
    if (!(major.lower() > 0 && std::isfinite(major.upper()))) return {};
    double const narrow = (area / major).lower();
    double const wide = (points * major).upper();
    if (!(narrow > 0 && narrow <= wide && std::isfinite(wide))) return {};

    // Width = w |det L| |t| / |L t| for a pen-space tangent t. Either
    // direction gives the same width. At a cusp there is no witness.
    auto tangent = [&](Direction const &local) {
        auto const page = world.apply(local).length();
        auto const t = pen.apply(local).length();
        if (!(page.lower() > 0 && t.lower() > 0 && std::isfinite(page.upper()) && std::isfinite(t.upper()))) {
            return Range(narrow, wide);
        }
        return area * t / page;
    };

    double low = std::numeric_limits<double>::infinity();
    double high = low;
    for (auto const &path : paths) {
        for (auto const &curve : path) {
            if (curve.isDegenerate()) continue;
            auto bezier = dynamic_cast<Geom::BezierCurve const *>(&curve);
            auto arc = dynamic_cast<Geom::EllipticalArc const *>(&curve);
            if (!bezier && !arc) return {};
            if (dashed || narrow == wide) {
                // A tangent on a gap proves nothing about a painted dash.
                return {StrokeKind::Bounded, narrow, wide, dashed};
            }
            auto direction = [](Geom::Point p, Geom::Point q) -> Direction {
                return {Range(q.x()) - p.x(), Range(q.y()) - p.y()};
            };
            if ((bezier && bezier->order() == 1) || (arc && arc->isChord())) {
                auto const line = tangent(direction(curve.initialPoint(), curve.finalPoint()));
                low = std::min(low, line.lower());
                high = std::min(high, line.upper());
                continue;
            }

            // The all-directions lower bound covers the entire curve. Regular
            // endpoint and midpoint tangents can only lower the upper bound.
            low = narrow;
            high = std::min(high, wide);
            if (!bezier || (bezier->order() != 2 && bezier->order() != 3)) continue;
            auto edge = [&](unsigned i) { return direction(bezier->controlPoint(i), bezier->controlPoint(i + 1)); };
            auto const first = edge(0);
            auto const last = edge(bezier->order() - 1);
            Direction mid{first.x + last.x, first.y + last.y};
            if (bezier->order() == 3) {
                auto const between = edge(1);
                mid = {mid.x + 2. * between.x, mid.y + 2. * between.y};
            }
            high = std::min({high, tangent(first).upper(), tangent(mid).upper(), tangent(last).upper()});
        }
    }
    if (!std::isfinite(high)) return {};
    low = std::max(narrow, low);
    high = std::min(wide, high);
    if (!(low <= high)) return {};
    return {StrokeKind::Bounded, low, high, false};
}

} // namespace

StrokeInspection inspect_stroke(SPShape const &shape, Geom::Affine const &local_to_document_px, double output_scale)
{
    auto style = shape.style;
    if (!style || !finite(local_to_document_px) || !std::isfinite(output_scale) || output_scale <= 0) return {};
    if (style->stroke.isNone() || !style->stroke_opacity.value) return {StrokeKind::Absent};
    double const width = style->stroke_width.computed;
    if (!std::isfinite(width) || width < 0) return {};
    // A hairline on a clone may supply a positive fallback width in its
    // shadow style. Only a zero-width hairline has no fixed source width.
    if (!width) return {style->stroke_extensions.hairline ? StrokeKind::Hairline : StrokeKind::Absent};
    if (style->vector_effect.stroke && !style->stroke_extensions.hairline) return {};
    auto const *curve = shape.curve();
    if (!curve || curve->empty()) return {};
    auto const pen = uses_even_stroke(style) ? pen_space(shape) : Geom::identity();
    if (!finite(pen)) return {};
    try {
        return measure(*curve, linear(local_to_document_px), linear(pen), width, output_scale,
                       !style->stroke_dasharray.get_computed().empty());
    } catch (std::invalid_argument const &) {
        return {}; // Invalid interval input.
    } catch (std::runtime_error const &) {
        return {}; // Empty interval, e.g. arithmetic overflow.
    }
}

} // namespace Inkscape::Preflight
