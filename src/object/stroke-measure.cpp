// SPDX-License-Identifier: GPL-2.0-or-later
#include "stroke-measure.h"
#include "even-stroke.h"

#include <algorithm>
#include <cmath>
#include <glibmm/i18n.h>
#include <glibmm/ustring.h>
#include <iomanip>
#include <set>
#include <utility>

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

thread_local SPItem const *mask_owner = nullptr;

std::optional<double> mask_scale(SPObject const *object)
{
    if (!mask_owner || !object || object->parent != mask_owner->getMaskObject()) return {};
    return clone_mask_pen(*mask_owner);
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

std::optional<double> clone_hairline_width(SPObject const *object)
{
    if (!object || !object->cloned) return {};
    std::optional<double> width;
    // The outermost override wins. The unit selector also stores a fallback
    // width for renderers without device hairlines, including our PDF writer.
    each_clone(object->parent, [&](SPObject const &use) {
        if (auto style = use.style; style && style->stroke_extensions.hairline) {
            width = style->stroke_width.set ? style->stroke_width.computed : 1.;
        }
    });
    return width;
}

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
    return clone || mask_scale(object).has_value();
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
    double scale = mask_scale(object).value_or(1.);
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

bool instance_mask_pen(SPObject const *part)
{
    return mask_scale(part).has_value();
}

bool can_set_mask_pen(SPItem const &owner)
{
    auto use = cast<SPUse>(owner.parent);
    auto mask = owner.getMaskObject();
    if (!owner.cloned || !use || use->cloned || !mask || mask->mask_content_units() ||
        (!is<SPShape>(&owner) && !is<SPGroup>(&owner))) return false;
    // Limit the override to direct, ordinary mask paths. Nested resources
    // still report Uneven and keep their existing rendering.
    bool ink = false;
    for (auto const &child : mask->children) {
        if (!is<SPItem>(&child)) continue;
        auto shape = cast<SPShape>(&child);
        if (!shape || shape->getMaskObject() || shape->hasMarkers() || child.hrefcount) return false;
        auto s = shape->style;
        if (s && !s->stroke.isNone() && !s->stroke_extensions.hairline && !s->vector_effect.stroke) ink = true;
    }
    return ink;
}

std::optional<double> clone_mask_pen(SPItem const &owner)
{
    auto value = owner.cloned && owner.parent ? owner.parent->getAttribute(MASK_PEN_SCALE) : nullptr;
    if (!value || !can_set_mask_pen(owner)) return {};
    char *end = nullptr;
    auto factor = g_ascii_strtod(value, &end);
    if (!end || *end || !std::isfinite(factor) || factor <= 0.) return {};
    return factor;
}

MaskOwner::MaskOwner(SPItem const &owner)
    : _before(mask_owner)
{
    mask_owner = &owner;
}

MaskOwner::~MaskOwner()
{
    mask_owner = _before;
}

// From the top of what "part" is in to the page: only a mask adds something.
static Geom::Affine around(SPObject const *part)
{
    Geom::Affine m;
    auto top = part;
    for (int depth = 0; depth < 20; ++depth) { // Masks can hold each other.
        while (is<SPItem>(top)) top = top->parent;
        auto mask = cast<SPMask>(top);
        if (!mask) break;
        auto owner = mask_owner && mask_owner->getMaskObject() == mask ? mask_owner : nullptr;
        if (!owner) {
            for (auto user : mask->hrefList) {
                auto other = cast<SPItem>(user);
                if (other && (!owner || (owner->cloned && !other->cloned))) owner = other;
            }
        }
        if (!owner) break;
        if (mask->mask_content_units()) {
            if (auto box = owner->geometricBounds()) m *= Geom::Scale(box->dimensions()) * Geom::Translate(box->min());
        }
        m *= owner->i2doc_affine();
        top = owner;
    }
    return m;
}

Geom::Affine to_page(SPItem const &item)
{
    return item.i2doc_affine() * around(&item);
}

Geom::Affine parent_to_page(SPItem const &item)
{
    auto parent = cast<SPItem>(item.parent);
    return (parent ? parent->i2doc_affine() : Geom::identity()) * around(&item);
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
    auto const pen = pen_space(to_page(item));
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
// Look at the painted shadow, not the style of the use. A group can
// contain both a solid stroke and a dashed one of the same width.
bool clone_dashes(SPItem const &item)
{
    auto const &style = *item.style;
    auto const &array = style.stroke_dasharray;
    if (!item.cloned || array.values.empty() || !style.stroke_opacity.value ||
        style.visibility.computed != SP_CSS_VISIBILITY_VISIBLE || style.vector_effect.stroke ||
        !array.is_valid() || clone_hairline_width(&item)) return false;
    for (SPObject const *p = &item; p; p = p->parent) {
        if (p->style && (!p->style->opacity.value || p->style->display.computed == SP_CSS_DISPLAY_NONE)) return false;
    }
    // An odd list repeats with marks and gaps exchanged.
    if (array.values.size() % 2) return true;
    for (size_t i = 1; i < array.values.size(); i += 2) {
        if (array.values[i].computed > 0) return true;
    }
    return false;
}

struct Walker {
    StrokeVisitor const &visit;
    std::set<SPObject *> stack;
    std::optional<Geom::Affine> tile; // The pattern we are in, to the page.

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
            bool const dashed = !resource && clone_dashes(item);
            // The singular values are half the sum and difference of the
            // lengths of the conformal and anti-conformal parts.
            auto stretched = [&](Geom::Affine const &m, double width) {
                auto a = std::hypot(m[0] + m[3], m[1] - m[2]);
                auto b = std::hypot(m[0] - m[3], m[1] + m[2]);
                visit(named, {width * (a + b) / 2, width * std::abs(a - b) / 2, resource, dashed});
            };
            if (style->vector_effect.stroke) {
                visit(named, {width, width, resource});
            } else if (has_even_stroke(&item)) {
                auto page_width = width * world.descrim() * stroke_scale(&item);
                // It is even in its tile, and stretches with it.
                if (tile && tile->descrim() > 0) stretched(*tile, page_width / tile->descrim());
                else visit(named, {page_width, page_width, resource, dashed});
            } else {
                stretched(world, width);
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
            auto const around = std::exchange(tile, content);
            if (auto root = pattern->rootPattern()) children(*root, content, &named, true);
            tile = around;
            stack.erase(pattern);
        }
        if (auto mask = item.getMaskObject(); mask && stack.insert(mask).second) {
            auto content = world;
            if (mask->mask_content_units()) {
                if (auto box = item.geometricBounds()) content = Geom::Scale(box->dimensions()) * world;
            }
            MaskOwner const instance(item);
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
    Walker{visit, {}, {}}.walk(root, is<SPRoot>(&root) ? Geom::identity() : root.i2doc_affine(), nullptr, false);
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
