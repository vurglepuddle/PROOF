// SPDX-License-Identifier: GPL-2.0-or-later
#include "stroke-measure.h"

#include <algorithm>
#include <cmath>
#include <glibmm/i18n.h>
#include <glibmm/ustring.h>
#include <iomanip>
#include <set>

#include "sp-marker.h"
#include "sp-mask.h"
#include "sp-pattern.h"
#include "sp-root.h"
#include "sp-shape.h"
#include "sp-string.h"
#include "sp-symbol.h"
#include "sp-use.h"
#include "style.h"

namespace Inkscape {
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
        if (item.isHidden()) return;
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
} // namespace Inkscape
