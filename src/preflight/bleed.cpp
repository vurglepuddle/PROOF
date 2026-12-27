// SPDX-License-Identifier: GPL-2.0-or-later
#include "bleed.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string_view>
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

using Range = boost::numeric::interval<double>;

bool plain(SPItem const &item)
{
    auto const *style = item.style;
    return style && !item.cloned && !item.isHidden() && style->visibility.computed == SP_CSS_VISIBILITY_VISIBLE &&
           style->opacity.as_double() == 1 && style->mix_blend_mode.value == SP_CSS_BLEND_NORMAL &&
           style->isolation.value != SP_CSS_ISOLATION_ISOLATE && !style->getFilterURI() &&
           !item.getClipObject() && !item.getMaskObject() && !item.getAttribute("clip-path") &&
           !item.getAttribute("mask") && !item.getAttribute("inkscape:path-effect") &&
           !item.getAttribute("proof:knockout") && !item.getAttribute("proof:overprint") &&
           !item.getAttribute("proof:overprint-fill") && !item.getAttribute("proof:overprint-stroke");
}

bool plain_rectangle(SPRect const &rect)
{
    if (!rect.document || !plain(rect) || rect.hasPathEffectRecursive() || rect.hasMarkers() ||
        rect.getAttribute("proof:ink") || rect.getAttribute("proof:ink-tint") ||
        rect.getAttribute("proof:ink-alternate")) return false;
    auto const &style = *rect.style;
    for (auto const *marker : style.marker_ptrs) {
        if (auto const *value = marker->value(); value && std::string_view(value) != "none") return false;
    }
    return style.stroke.isNone() && !(style.stroke.href && style.stroke.href->getURI()) &&
           style.fill_opacity.as_double() == 1 && style.fill.isColor() &&
           style.fill.paintOrigin == SP_CSS_PAINT_ORIGIN_NORMAL && !(style.fill.href && style.fill.href->getURI()) &&
           style.fill.getColor().getOpacity() == 1;
}

bool solid(SPRect const &rect, PaintInspection const &fill)
{
    if (fill.incomplete || fill.white || fill.has_spot || !plain_rectangle(rect)) return false;
    auto const &style = *rect.style;
    auto const &colour = style.fill.getColor();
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

std::optional<Range> determinant(Geom::Affine const &m)
{
    for (unsigned i = 0; i < 6; ++i) {
        if (!std::isfinite(m[i])) return {};
    }
    auto const det = Range(m[0]) * m[3] - Range(m[1]) * m[2];
    if (!std::isfinite(det.lower()) || !std::isfinite(det.upper()) ||
        !(det.lower() > 0 || det.upper() < 0)) return {};
    return det;
}

// Only a plain rectangle has no paint beyond this enclosure. Use outward
// rounding throughout the transform. The point must miss the closed bounds.
bool misses(SPItem const &item, Geom::Point const &point)
{
    auto const *rect = cast<SPRect>(&item);
    if (!rect || !plain_rectangle(*rect)) return false;
    auto const box = rectangle(*rect);
    if (!box) return false;
    auto const m = rect->i2doc_affine();
    if (!determinant(m)) return false;
    Range const x(box->left(), box->right()), y(box->top(), box->bottom());
    auto const u = x * m[0] + y * m[2] + m[4];
    auto const v = x * m[1] + y * m[3] + m[5];
    if (!std::isfinite(u.lower()) || !std::isfinite(u.upper()) ||
        !std::isfinite(v.lower()) || !std::isfinite(v.upper())) return false;
    return point.x() < u.lower() || point.x() > u.upper() || point.y() < v.lower() || point.y() > v.upper();
}

bool unobstructed(SPRect const &rect, Geom::Point const &point)
{
    // Bound the work per candidate even on a sheet with many crossings.
    unsigned remaining = 64;
    for (SPItem const *item = &rect; item; item = cast<SPItem>(item->parent)) {
        if (item != &rect && !plain(*item)) return false;
        if (item == rect.document->getRoot()) return true;
        if (!item->parent || (item != &rect && item->tag() != tag_of<SPGroup>)) return false;
        auto const &siblings = item->parent->children;
        for (auto it = siblings.iterator_to(*item); ++it != siblings.end();) {
            auto const *later = cast<SPItem>(&*it);
            if (!later) continue;
            if (!remaining || !misses(*later, point)) return false;
            --remaining;
        }
    }
    return false;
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

bool misses_picture(Geom::Rect const &local_pixels, Geom::Affine const &m, Geom::Rect const &page_part)
{
    // A rotated or sheared picture can miss a whole sheet inside a corner
    // of its bounding box. Enclose that sheet's clipped area in local space
    // with outward rounding so a thin intersection cannot disappear.
    try {
        auto const det = determinant(m);
        if (!det) return false;
        auto const dx = Range(page_part.left(), page_part.right()) - m[4];
        auto const dy = Range(page_part.top(), page_part.bottom()) - m[5];
        auto const x = (dx * m[3] - dy * m[2]) / *det;
        auto const y = (dy * m[0] - dx * m[1]) / *det;
        if (!std::isfinite(x.lower()) || !std::isfinite(x.upper()) ||
            !std::isfinite(y.lower()) || !std::isfinite(y.upper())) return false;
        return x.upper() <= local_pixels.left() || x.lower() >= local_pixels.right() ||
               y.upper() <= local_pixels.top() || y.lower() >= local_pixels.bottom();
    } catch (std::invalid_argument const &) {
        return false;
    } catch (std::runtime_error const &) {
        return false;
    }
}

std::optional<TextTrimGap> text_near_trim(Geom::Rect const &bounds, Geom::Rect const &trim,
                                          double output_scale, double margin_mm)
{
    if (!(margin_mm > 0 && std::isfinite(margin_mm) && output_scale > 0 && std::isfinite(output_scale)) ||
        !valid(trim) || !valid(bounds) || bounds.left() >= trim.right() || bounds.right() <= trim.left() ||
        bounds.top() >= trim.bottom() || bounds.bottom() <= trim.top()) return {};

    // TrimEdge order. Compare distances directly so a small page can have
    // a margin wider than half its width without inverting an inset box.
    std::array const gaps = {bounds.top() - trim.top(), trim.right() - bounds.right(),
                             trim.bottom() - bounds.bottom(), bounds.left() - trim.left()};
    auto const nearest = std::min_element(gaps.begin(), gaps.end());
    double const gap = *nearest * (output_scale * (25.4 / 96));
    // Equality is allowed. Account for rounding the unit conversion.
    if (!std::isfinite(gap) || margin_mm - gap <= 8 * std::numeric_limits<double>::epsilon() * margin_mm) return {};
    return TextTrimGap{static_cast<TrimEdge>(nearest - gaps.begin()), gap};
}

std::optional<Geom::Point> bleed_witness(SPItem const &item, Geom::Affine const &m,
                                         Geom::Rect const &trim, PaintInspection const &fill,
                                         std::optional<TrimEdge> edge)
{
    auto const *rect = cast<SPRect>(&item);
    if (!rect || !valid(trim) || !solid(*rect, fill)) return {};
    auto const box = rectangle(*rect);
    if (!box) return {};

    // Independently enclose the inverse image with outward rounding. A
    // strictly interior point and a nonsingular map imply an open patch of
    // solid fill on both sides. Merely grazing the edge cannot qualify.
    try {
        auto const det = determinant(m);
        if (!det) return {};
        auto const inverse = m.inverse();
        for (unsigned i = 0; i < 4; ++i) {
            if (edge && unsigned(*edge) != i) continue;
            auto const a = trim.corner(i), b = trim.corner((i + 1) % 4);
            auto const p = candidate(a, b, inverse, *box);
            if (!p) continue;
            auto const along = a.x() == b.x() ? Geom::Y : Geom::X;
            if (!trim[along].interiorContains((*p)[along])) continue;
            auto const dx = Range(p->x()) - m[4], dy = Range(p->y()) - m[5];
            auto const x = (dx * m[3] - dy * m[2]) / *det;
            auto const y = (dy * m[0] - dx * m[1]) / *det;
            if (box->left() < x.lower() && x.upper() < box->right() &&
                box->top() < y.lower() && y.upper() < box->bottom() && unobstructed(*rect, *p)) return p;
        }
    } catch (std::invalid_argument const &) {
        return {}; // Invalid interval input.
    } catch (std::runtime_error const &) {
        return {}; // Empty interval, e.g. arithmetic overflow.
    }
    return {};
}

} // namespace Inkscape::Preflight
