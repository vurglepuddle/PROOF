// SPDX-License-Identifier: GPL-2.0-or-later
#include "plate-scene.h"

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include "display/cairo-utils.h"
#include "document.h"
#include "extension/internal/pdfoutput/overprint.h"
#include "object/even-stroke.h"
#include "object/fillable-path.h"
#include "object/paint-visibility.h"
#include "object/sp-clippath.h"
#include "object/sp-item-group.h"
#include "object/sp-marker.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/sp-shape.h"
#include "object/sp-symbol.h"
#include "object/sp-use.h"
#include "page-manager.h"
#include "style.h"

namespace Inkscape::Ink {

void PlatePath::append(cairo_t *cr) const
{
    feed_pathvector_to_cairo(cr, *path);
}

namespace {

#ifdef WITH_CAPYPDF
namespace PDF = Extension::Internal::PdfBuilder;
#endif

std::optional<PlatePen> pen(SPStyle const &style)
{
    if (style.stroke_extensions.hairline || style.vector_effect.stroke) return {};
    PlatePen p;
    p.width = style.stroke_width.computed;
    p.miter_limit = style.stroke_miterlimit.value;
    p.dashes = style.stroke_dasharray.get_computed();
    p.dash_offset = style.stroke_dashoffset.computed;
    if (!std::isfinite(p.width) || !std::isfinite(p.miter_limit) || p.miter_limit < 1 ||
        !std::isfinite(p.dash_offset) || p.dashes.size() > 65536 ||
        !std::ranges::all_of(p.dashes, [](double v) { return std::isfinite(v) && v >= 0; })) return {};
    switch (style.stroke_linecap.as_enum()) {
        case SP_STROKE_LINECAP_ROUND: p.cap = CAIRO_LINE_CAP_ROUND; break;
        case SP_STROKE_LINECAP_SQUARE: p.cap = CAIRO_LINE_CAP_SQUARE; break;
        case SP_STROKE_LINECAP_BUTT: p.cap = CAIRO_LINE_CAP_BUTT; break;
        default: return {};
    }
    switch (style.stroke_linejoin.as_enum()) {
        case SP_STROKE_LINEJOIN_ROUND: p.join = CAIRO_LINE_JOIN_ROUND; break;
        case SP_STROKE_LINEJOIN_BEVEL: p.join = CAIRO_LINE_JOIN_BEVEL; break;
        case SP_STROKE_LINEJOIN_MITER: p.join = CAIRO_LINE_JOIN_MITER; break;
        default: return {};
    }
    return p;
}

Geom::OptRect paint_bounds(PlatePath const &outline)
{
    auto box = outline.path->boundsFast();
    if (!box || !box->isFinite()) return {};
    if (auto const &pen = outline.pen) {
        // Include both a miter tip and the corner of a projecting square
        // cap. Expand before applying any non-uniform scale or shear.
        box->expandBy(0.5 * pen->width * std::max(1.5, pen->miter_limit));
    }
    return *box * outline.to_document;
}

struct Capture {
    PlateScene &scene;
    PaintResolver resolver;
    std::set<InkId> spots;
    unsigned items = 0;

    void unknown(SPItem const &item)
    {
        // The bounds of an unsupported item are an exclusion, never evidence
        // that the bounding rectangle is painted. No bound excludes the page.
        scene.ops.emplace_back(UnknownArea{item.visualBounds(item.i2doc_affine())});
    }

    void path(SPShape const &shape, bool blocked)
    {
        auto const &style = *shape.style;
        if (shape.hasMarkers()) return unknown(shape);
        if (!shape.curve() || shape.curve()->empty()) return;
        auto const path = std::make_shared<Geom::PathVector const>(*shape.curve());
        auto const flags = PaintResolver::instance_overprint(shape);
        if (!flags.unknown.empty()) return unknown(shape);
        auto const mode = flags.mode.value_or(1);
        for (auto layer : style.paint_order.get_layers()) {
            bool const stroke = layer == SP_CSS_PAINT_ORDER_STROKE;
            if (!stroke && layer != SP_CSS_PAINT_ORDER_FILL) continue;
            if (stroke ? style.stroke.isNone() : style.fill.isNone()) continue;
            if (!stroke && !std::ranges::any_of(*path, can_fill_subpath)) continue;
            PlatePath outline{path, shape.i2doc_affine(), style.fill_rule.computed == SP_WIND_RULE_EVENODD, {}};
            if (stroke) {
                if (!style.stroke_extensions.hairline && style.stroke_width.computed < 1e-9) continue;
                outline.pen = pen(style);
                if (!outline.pen) {
                    unknown(shape);
                    continue;
                }
                if (uses_even_stroke(&style)) {
                    auto const tr = pen_space(shape);
                    outline.path = std::make_shared<Geom::PathVector const>(*path * tr);
                    outline.to_document = tr.inverse() * outline.to_document;
                }
            }
            auto paint = stroke ? resolver.stroke(style, shape) : resolver.fill(style, shape);
            if (paint.alpha == 0 || std::holds_alternative<std::monostate>(paint.value)) continue;
            bool const op = stroke ? flags.stroke : flags.fill;
            auto const *colour = std::get_if<InkColour>(&paint.value);
            bool const named = colour && (colour->source == SourceSpace::Separation ||
                                          colour->source == SourceSpace::All || colour->source == SourceSpace::None);
            if (op || named) {
#ifdef WITH_CAPYPDF
                // The PDF writer can fall back to preview colour for a
                // malformed Registration, None or stop-only ink. Require its
                // solid swatch check even for knockout paint. A transparent
                // ancestor only blocks overprint, not the ink itself.
                auto result = PDF::qualify_overprint(resolver, shape, style, stroke, mode, op && blocked);
                std::visit([&](auto &value) { paint.value = std::move(value); }, result);
#else
                paint.value = UnknownPaint{"PDF ink qualification unavailable."};
#endif
            }
            if (auto ink = std::get_if<InkColour>(&paint.value)) {
                for (auto const &spot : ink->spots) spots.insert(spot.ink);
            }
            auto const bounds = paint_bounds(outline);
            scene.ops.emplace_back(PlatePaint{std::move(outline), std::move(paint), op, mode, bounds});
        }
    }

    void visit(SPItem const &item, unsigned depth = 0, bool blocked = false)
    {
        if (++items > 100000 || depth > 128) {
            throw std::runtime_error("Too many objects or nested groups for an ink sample.");
        }
        if (!item.style) return unknown(item);
        if (paint_hidden(item) || is<SPMarker>(&item) || (is<SPSymbol>(&item) && !item.cloned)) return;
        auto const &style = *item.style;
        auto const opacity = style.opacity.as_double();
        if (!opacity) return;
        auto const knockout = item.getAttribute("proof:knockout");
        if (item.getMaskObject() || item.isFiltered() || style.mix_blend_mode.value != SP_CSS_BLEND_NORMAL ||
            (knockout && std::string_view(knockout) != "false") || item.getAttribute("proof:isolation") ||
            (depth && is<SPRoot>(&item))) {
            return unknown(item);
        }
#ifdef WITH_CAPYPDF
        blocked |= PDF::blocks_overprint(item);
#endif
        // Each returned part is a further intersection. Never interpret an
        // empty part as an absent clip.
        std::size_t clips = 0;
        if (auto clip = item.getClipObject()) {
            auto parts = clip->getParts(item.geometricBounds(), item.i2doc_affine());
            if (std::ranges::any_of(parts, [](auto const &part) { return part.path.empty(); })) return;
            for (auto &part : parts) {
                auto path = std::make_shared<Geom::PathVector const>(std::move(part.path));
                scene.ops.emplace_back(BeginClip{{std::move(path), Geom::identity(), part.evenodd, {}}});
                ++clips;
            }
        }
        bool const group = opacity < 1 || style.isolation.value == SP_CSS_ISOLATION_ISOLATE;
        if (group) scene.ops.emplace_back(GroupSpec{true, false, opacity});
        if (auto shape = cast<SPShape>(&item)) {
            path(*shape, blocked);
        } else if (auto use = cast<SPUse>(&item)) {
            if (use->child) visit(*use->child, depth + 1, blocked);
            else unknown(item);
        } else if (auto children = cast<SPGroup>(&item)) {
            for (auto const &node : children->children) {
                if (auto child = cast<SPItem>(&node)) visit(*child, depth + 1, blocked);
            }
        } else {
            unknown(item);
        }
        if (group) scene.ops.emplace_back(EndGroup{});
        for (std::size_t i = 0; i < clips; ++i) scene.ops.emplace_back(EndClip{});
    }
};

} // namespace

PlateScene PlateScene::capture(SPDocument &document, unsigned page)
{
    document.ensureUpToDate();
    auto &pages = document.getPageManager();
    if (page == 0 || page > static_cast<unsigned>(std::max(1, pages.getPageCount()))) {
        throw std::runtime_error("Choose one page by number for ink samples.");
    }
    auto const sheet = pages.getPage(page - 1);
    PlateScene scene{sheet ? sheet->getDocumentRect() : *document.preferredBounds(), {}, {}, {}};
    Capture capture{scene, PaintResolver(document), {}};
    auto const &context = capture.resolver.context();
    if (!context.colour.cmyk || !context.colour.unknown.empty()) {
        throw std::runtime_error("Ink samples require a CMYK document with a valid colour setup.");
    }
    capture.visit(*document.getRoot());
    scene.spots.assign(capture.spots.begin(), capture.spots.end());
    auto const inks = context.inks->inks();
    for (InkId id = 0; id < FirstSpot; ++id) scene.names.push_back(inks[id].name);
    for (auto id : scene.spots) scene.names.push_back(inks[id].name);
    return scene;
}

} // namespace Inkscape::Ink
