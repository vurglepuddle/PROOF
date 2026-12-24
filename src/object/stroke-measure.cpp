// SPDX-License-Identifier: GPL-2.0-or-later
#include "stroke-measure.h"
#include "even-stroke.h"

#include <algorithm>
#include <cmath>
#include <glibmm/i18n.h>
#include <glibmm/ustring.h>
#include <iomanip>
#include <set>

#include "sp-marker.h"
#include "sp-flowtext.h"
#include "sp-flowregion.h"
#include "sp-text.h"
#include "sp-mask.h"
#include "sp-pattern.h"
#include "sp-root.h"
#include "sp-shape.h"
#include "sp-string.h"
#include "sp-symbol.h"
#include "sp-use.h"
#include "style.h"

namespace Inkscape {
namespace {
bool flagged(SPObject const &object)
{
    auto value = object.getAttribute(EVEN_STROKE);
    return value && std::string_view(value) == "true";
}

// The clones an object is shown through, from the inside out, itself included.
template <typename Visit> void each_clone(SPObject const *object, Visit &&visit)
{
    for (auto o = object; o; o = o->parent) {
        if (is<SPUse>(o)) visit(*o);
        if (!o->cloned && (is<SPUse>(o) || is<SPGroup>(o))) return;
    }
}
} // namespace

bool has_even_stroke(SPObject const *object)
{
    for (auto o = object; o; o = o->parent) {
        if (is<SPShape>(o) || is<SPText>(o) || is<SPFlowtext>(o)) {
            if (flagged(*o)) return true;
            break;
        }
        if (is<SPGroup>(o) || is<SPUse>(o)) break;
    }
    bool clone = false;
    each_clone(object, [&](SPObject const &use) { clone |= flagged(use); });
    return clone;
}

double clone_stroke_scale(SPObject const &clone)
{
    auto value = flagged(clone) ? clone.getAttribute(STROKE_SCALE) : nullptr;
    if (!value) return 1;
    auto const scale = g_ascii_strtod(value, nullptr);
    return std::isfinite(scale) && scale > 0 ? scale : 1;
}

double stroke_scale(SPObject const *object)
{
    double scale = 1;
    each_clone(object, [&](SPObject const &use) { scale *= clone_stroke_scale(use); });
    return scale;
}

bool uses_even_stroke(SPStyle const *style)
{
    return style && !style->stroke.isNone() && style->stroke_width.computed > 0 && style->stroke_opacity.value &&
           !style->stroke_extensions.hairline && !style->vector_effect.stroke &&
           has_even_stroke(style->object);
}

// A stretch can precede the first stroke. Such a leaf needs the editing
// instruction, but no outline or private-record refusal on export.
bool shows_even_stroke(SPObject const &object)
{
    if (!has_even_stroke(&object)) return false;
    auto visible = [&](auto &&self, SPObject const &node) -> bool {
        auto s = node.style;
        if (!s || !s->opacity.value || s->display.computed == SP_CSS_DISPLAY_NONE ||
            is<SPFlowregion>(&node) || is<SPFlowregionExclude>(&node)) return false;
        bool ink = !s->stroke.isNone() && s->stroke_width.computed > 0 && s->stroke_opacity.value &&
                   !s->vector_effect.stroke && !s->stroke_extensions.hairline;
        if (is<SPShape>(&node)) return ink;
        for (auto const &child : node.children) {
            if (is<SPString>(&child) ? ink : self(self, child)) return true;
        }
        return false;
    };
    return visible(visible, object);
}

Geom::Affine pen_space(Geom::Affine const &m)
{
    auto d = m.descrim();
    if (!std::isfinite(d) || m.isSingular(1e-15) || m.withoutTranslation().preservesAngles(1e-12)) {
        return Geom::identity();
    }
    // Keep the handedness and rotation of the first axis. Besides making a
    // pure turn a no-op this also keeps absolute marker angles meaningful.
    auto x = Geom::unit_vector(Geom::Point(m[0], m[1]));
    auto sign = m.det() < 0 ? -1. : 1.;
    auto basis = Geom::Affine(x.x(), x.y(), -sign * x.y(), sign * x.x(), 0, 0);
    return m.withoutTranslation() * basis.inverse() * Geom::Scale(1 / d);
}

Geom::Affine pen_space(SPItem const &item)
{
    if (!has_even_stroke(&item)) return Geom::identity();
    auto const pen = pen_space(item.i2doc_affine());
    auto const scale = stroke_scale(&item);
    return scale == 1 ? pen : pen * Geom::Scale(1 / scale);
}

bool PrintedStroke::uneven() const
{
    return major - minor > 1e-6 * major;
}

std::string PrintedStroke::description() const
{
    auto mm = [](double px) {
        return Glib::ustring::format(std::setprecision(5), px * 25.4 / 96.);
    };
    return Glib::ustring::compose(_("Uneven: %1 mm / %2 mm"), mm(major), mm(minor));
}

namespace {
struct Walker {
    StrokeVisitor const &visit;
    std::set<SPObject *> stack;

    void children(SPObject &parent, Geom::Affine const &world, SPItem *owner, bool resource)
    {
        for (auto &child : parent.children) {
            if (auto item = cast<SPItem>(&child)) {
                walk(*item, item->transform * world, owner, resource);
            }
        }
    }

    void walk(SPItem &item, Geom::Affine world, SPItem *owner, bool resource)
    {
        if (item.isHidden() || is<SPFlowregion>(&item) || is<SPFlowregionExclude>(&item)) return;
        auto &named = owner ? *owner : item;
        auto style = item.style;
        auto shape = cast<SPShape>(&item);
        bool paint = shape != nullptr;
        for (auto &child : item.children) {
            if (is<SPString>(&child)) paint = true;
        }
        if (paint && !style->stroke.isNone() && !style->stroke_extensions.hairline &&
            style->stroke_width.computed > 0) {
            auto width = style->stroke_width.computed;
            // The singular values are half the sum and difference of the
            // lengths of the conformal and anti-conformal parts.
            auto a = std::hypot(world[0] + world[3], world[1] - world[2]);
            auto b = std::hypot(world[0] - world[3], world[1] + world[2]);
            if (style->vector_effect.stroke) {
                visit(named, {width, width, resource});
            } else if (has_even_stroke(&item)) {
                auto page_width = width * world.descrim() * stroke_scale(&item);
                visit(named, {page_width, page_width, resource});
            } else {
                visit(named, {width * (a + b) / 2, width * std::abs(a - b) / 2, resource});
            }
        }
        if (shape && shape->hasMarkers()) {
            for (auto const &[loc, marker, m] : shape->get_markers()) {
                if (!stack.insert(marker).second) continue;
                children(*marker, marker->c2p * m * world, &named, true);
                stack.erase(marker);
            }
        }
        if (paint) for (auto server : {style->getFillPaintServer(), style->getStrokePaintServer()}) {
            auto pattern = cast<SPPattern>(server);
            if (!pattern || !stack.insert(pattern).second) continue;
            auto content = pattern->getTransform() * world;
            if (pattern->viewbox()) {
                content = pattern->c2p * content;
            } else if (pattern->patternContentUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX) {
                if (auto box = item.geometricBounds()) content = Geom::Scale(box->dimensions()) * content;
            }
            if (auto root = pattern->rootPattern()) children(*root, content, &named, true);
            stack.erase(pattern);
        }
        if (auto mask = item.getMaskObject(); mask && stack.insert(mask).second) {
            auto content = world;
            if (mask->mask_content_units()) {
                if (auto box = item.geometricBounds()) content = Geom::Scale(box->dimensions()) * world;
            }
            children(*mask, content, &named, true);
            stack.erase(mask);
        }
        if (auto use = cast<SPUse>(&item)) {
            if (auto child = use->child) walk(*child, child->transform * world, &named, resource);
        } else {
            if (auto symbol = cast<SPSymbol>(&item)) world = symbol->c2p * world;
            if (auto svg = cast<SPRoot>(&item)) world = svg->c2p * world;
            children(item, world, owner, resource);
        }
    }
};
} // namespace

void measure_strokes(SPItem &root, StrokeVisitor const &visit)
{
    Walker{visit, {}}.walk(root, is<SPRoot>(&root) ? Geom::identity() : root.i2doc_affine(), nullptr, false);
}

std::optional<double> shown_stroke_width(SPItem &item)
{
    std::optional<double> width;
    measure_strokes(item, [&](SPItem &, PrintedStroke const &pen) {
        // Of an uneven pen, the width its area would have if it were even.
        if (!width && !pen.resource) width = std::sqrt(pen.major * pen.minor);
    });
    return width;
}
} // namespace Inkscape
