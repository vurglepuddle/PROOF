// SPDX-License-Identifier: GPL-2.0-or-later
#include "bleed.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <2geom/affine.h>
#include <2geom/rect.h>
#include <boost/numeric/interval.hpp>

#include "colors/spaces/base.h"
#include "document.h"
#include "object/sp-rect.h"
#include "object/sp-root.h"
#include "paint.h"
#include "style.h"

namespace Inkscape::Preflight {
namespace {

// An ordinary opaque shape above everything else needs no scene compositor.
// Even an apparently distant higher sibling might carry a filter or marker.
bool unobstructed(SPRect const &rect)
{
    if (!rect.document || rect.hasPathEffectRecursive()) return false;
    for (SPItem const *item = &rect; item; item = cast<SPItem>(item->parent)) {
        auto const *style = item->style;
        if (!style || item->cloned || item->isHidden() || style->visibility.computed != SP_CSS_VISIBILITY_VISIBLE ||
            style->opacity.as_double() != 1 || style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL ||
            style->isolation.value == SP_CSS_ISOLATION_ISOLATE || style->getFilterURI() ||
            item->getClipObject() || item->getMaskObject() || item->getAttribute("clip-path") ||
            item->getAttribute("mask") || item->getAttribute("inkscape:path-effect") ||
            item->getAttribute("proof:knockout") || item->getAttribute("proof:overprint") ||
            item->getAttribute("proof:overprint-fill") || item->getAttribute("proof:overprint-stroke")) return false;
        if (item == rect.document->getRoot()) return true;
        if (!item->parent || (item != &rect && item->tag() != tag_of<SPGroup>)) return false;
        auto const &siblings = item->parent->children;
        for (auto it = siblings.iterator_to(*item); ++it != siblings.end();) {
            if (is<SPItem>(&*it)) return false;
        }
    }
    return false;
}

bool solid(SPRect const &rect, PaintInspection const &fill)
{
    if (fill.incomplete || fill.white || fill.has_spot || rect.hasMarkers() ||
        rect.getAttribute("proof:ink") || rect.getAttribute("proof:ink-tint") ||
        rect.getAttribute("proof:ink-alternate")) return false;
    auto const &style = *rect.style;
    if (!style.stroke.isNone() || style.fill_opacity.as_double() != 1 || !style.fill.isColor() ||
        style.fill.paintOrigin != SP_CSS_PAINT_ORIGIN_NORMAL ||
        (style.fill.href && style.fill.href->getURI())) return false;
    auto const &colour = style.fill.getColor();
    if (colour.getOpacity() != 1) return false;
    using Colors::Space::Type;
    auto const type = colour.getSpace()->getType();
    return (fill.model == PaintModel::CMYK && type == Type::CMYK) ||
           (fill.model == PaintModel::RGB && (type == Type::RGB || type == Type::CSSNAME));
}

bool valid(Geom::Rect const &r)
{
    return std::isfinite(r.left()) && std::isfinite(r.top()) &&
           std::isfinite(r.right()) && std::isfinite(r.bottom()) &&
           r.left() < r.right() && r.top() < r.bottom();
}

// Use the actual path coordinates. A stale or deformed rectangle must not
// acquire a witness from its SVG x/y/width/height or its bounding box.
std::optional<Geom::Rect> rectangle(SPRect const &rect)
{
    auto const *paths = rect.curve();
    if (rect.type == SP_GENERIC_PATH || rect.rx.computed || rect.ry.computed || !paths || paths->size() != 1) return {};
    auto const &path = paths->front();
    if (!path.closed() || path.size() != 4) return {};
    Geom::Rect const box(path[0].initialPoint(), path[2].initialPoint());
    if (!valid(box)) return {};
    for (unsigned i = 0; i < 4; ++i) {
        if (!path[i].isLineSegment() || path[i].initialPoint() != box.corner(i) ||
            path[i].finalPoint() != box.corner((i + 1) % 4)) return {};
    }
    return box;
}

// Intersect the preimage of a trim edge with the two local coordinate
// ranges. This floating-point calculation only proposes a candidate.
std::optional<Geom::Point> candidate(Geom::Point a, Geom::Point b, Geom::Affine const &inverse,
                                     Geom::Rect const &box)
{
    auto const start = a * inverse, delta = b * inverse - start;
    double lo = 0, hi = 1;
    for (auto axis : {Geom::X, Geom::Y}) {
        if (delta[axis] == 0) {
            if (!box[axis].interiorContains(start[axis])) return {};
            continue;
        }
        auto x = (box.min()[axis] - start[axis]) / delta[axis];
        auto y = (box.max()[axis] - start[axis]) / delta[axis];
        if (x > y) std::swap(x, y);
        lo = std::max(lo, x);
        hi = std::min(hi, y);
    }
    if (!(lo < hi)) return {};
    return a + (b - a) * std::midpoint(lo, hi);
}

} // namespace

std::optional<Geom::Point> bleed_witness(SPItem const &item, Geom::Affine const &m,
                                         Geom::Rect const &trim, PaintInspection const &fill,
                                         std::optional<TrimEdge> edge)
{
    auto const *rect = cast<SPRect>(&item);
    if (!rect || !valid(trim) || !unobstructed(*rect) || !solid(*rect, fill)) return {};
    auto const box = rectangle(*rect);
    if (!box) return {};
    for (unsigned i = 0; i < 6; ++i) {
        if (!std::isfinite(m[i])) return {};
    }

    // Independently enclose the inverse image with outward rounding. A
    // strictly interior point and a nonsingular map imply an open patch of
    // solid fill on both sides. Merely grazing the edge cannot qualify.
    try {
        using Range = boost::numeric::interval<double>;
        auto const det = Range(m[0]) * m[3] - Range(m[1]) * m[2];
        if (!std::isfinite(det.lower()) || !std::isfinite(det.upper()) ||
            !(det.lower() > 0 || det.upper() < 0)) return {};
        auto const inverse = m.inverse();
        for (unsigned i = 0; i < 4; ++i) {
            if (edge && unsigned(*edge) != i) continue;
            auto const a = trim.corner(i), b = trim.corner((i + 1) % 4);
            auto const p = candidate(a, b, inverse, *box);
            if (!p) continue;
            auto const along = a.x() == b.x() ? Geom::Y : Geom::X;
            if (!trim[along].interiorContains((*p)[along])) continue;
            auto const dx = Range(p->x()) - m[4], dy = Range(p->y()) - m[5];
            auto const x = (dx * m[3] - dy * m[2]) / det;
            auto const y = (dy * m[0] - dx * m[1]) / det;
            if (box->left() < x.lower() && x.upper() < box->right() &&
                box->top() < y.lower() && y.upper() < box->bottom()) return p;
        }
    } catch (std::invalid_argument const &) {
        return {}; // Invalid interval input.
    } catch (std::runtime_error const &) {
        return {}; // Empty interval, e.g. arithmetic overflow.
    }
    return {};
}

} // namespace Inkscape::Preflight
