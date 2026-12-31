// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file
 * Style information for rendering.
 *//*
 * Authors:
 *   Krzysztof Kosiński <tweenk.pl@gmail.com>
 *
 * Copyright (C) 2010 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "display/nr-style.h"
#include "style.h"

#include "colors/document-colors.h"
#include "colors/manager.h"
#include "colors/spaces/base.h"
#include "colors/spaces/cms.h"
#include "display/cairo-utils.h"
#include "display/drawing-context.h"
#include "display/drawing-pattern.h"
#include "display/drawing-surface.h"
#include "display/stroke-transform.h"
#include "display/stroke-dashes.h"

#include "object/mask-paint.h"
#include "object/sp-gradient.h"
#include "object/sp-item.h"
#include "object/sp-paint-server.h"
#include "object/sp-stop.h"
#include "spot-ink.h"

namespace Inkscape {

StrokeTransformStyle stroke_style(SPStyle const &style)
{
    return {
        .width_set = style.stroke_width.set && !style.stroke_width.inherit,
        .width_inherit = style.stroke_width.inherit,
        .dash_set = style.stroke_dasharray.set && !style.stroke_dasharray.inherit,
        .offset_set = style.stroke_dashoffset.set && !style.stroke_dashoffset.inherit,
        .has_dashes = !style.stroke_dasharray.values.empty(),
        .own_decoration = !style.text_decoration.style_td || style.text_decoration.style_td == &style,
        .hairline = style.stroke_extensions.hairline
    };
}

// Resolve both looks while the swatch and its colour spaces are available
// on the document thread. Keep normal output on the original paint server.
static std::unique_ptr<SpotPreviewColors> spot_preview(SPPaintServer *ps)
{
    using Type = Colors::Space::Type;
    auto const swatch = cast<SPGradient>(ps);
    if (!swatch || !swatch->getAttribute("proof:ink") || !swatch->isSolid() || !swatch->document) return {};
    auto const ink = SpotInk::read(swatch->getRepr());
    if (!ink || ink->name == "All" || ink->name == "None" || ink->name == "Cyan" ||
        ink->name == "Magenta" || ink->name == "Yellow" || ink->name == "Black" ||
        ink->alternate.getOpacity() != 1) return {};
    auto const model = ink->alternate.getSpace()->getComponentType();
    if (model != Type::LAB && model != Type::RGB) return {}; // CMYK already has process values.
    auto const stop = swatch->getFirstStop();
    if (!stop || !SpotInk::shows(*ink, stop->getColor())) return {};

    auto const doc = swatch->document;
    // In a CMYK document interpret() would convert an RGB definition to
    // the press space before we even show its original colour.
    bool const cmyk = Colors::DocumentColors::mode(doc) == Type::CMYK;
    auto const source = [doc, cmyk](Colors::Color const &value) {
        return cmyk ? value : Colors::DocumentColors::interpret(doc, value);
    };
    auto const shown = source(SpotInk::display_color(ink->alternate, ink->tint)).converted(Type::RGB);
    std::shared_ptr<Colors::Space::AnySpace> press;
    if (cmyk) press = Colors::DocumentColors::assignedSpace(doc);
    if (!press) press = Colors::Manager::get().find(Type::CMYK);
    if (!shown || !press) return {};
    // A process tint scales the four separations of the solid. Converting
    // the already tinted Lab colour would give a different recipe.
    auto const full = source(ink->alternate).converted(press);
    if (!full || full->getValues().size() < 4) return {};
    auto amounts = full->getValues();
    amounts.resize(4);
    for (auto &value : amounts) value *= ink->tint;
    auto const process = Colors::Color(press, std::move(amounts)).converted(Type::RGB);
    if (!process) return {};
    auto const rgb = [](Colors::Color const &color) {
        return SpotPreviewColors::RGB{color[0], color[1], color[2]};
    };
    return std::make_unique<SpotPreviewColors>(SpotPreviewColors{rgb(*shown), rgb(*process), stop->getColor().getOpacity()});
}

void NRStyleData::Paint::clear()
{
    spot.reset();
    server.reset();
    type = PaintType::NONE;
}

void NRStyleData::Paint::set(Colors::Color const &c)
{
    clear();
    type = PaintType::COLOR;
    color = c;
}

void NRStyleData::Paint::set(SPPaintServer *ps, bool mask)
{
    clear();
    if (ps) {
        type = PaintType::SERVER;
        server = create_drawing_paintserver(ps, mask);
        spot = spot_preview(ps);
    }
}

void NRStyleData::Paint::set(SPIPaint const *paint, bool mask)
{
    if (mask && paint->isColor() && !paint->isPaintserver()) {
        auto const &value = paint->getColor();
        if (auto coverage = MaskPaint::black_coverage(value)) {
            set(MaskPaint::grey(*coverage, value.getOpacity()));
            return;
        }
    }
    if (paint->isPaintserver()) {
        SPPaintServer* server = paint->href->getObject();
        if (server && server->isValid()) {
            set(server, mask);
        } else if (paint->isColor()) {
            set(paint->getColor());
        } else {
            clear();
        }
    } else if (paint->isColor()) {
        set(paint->getColor());
    } else if (paint->isNone()) {
        clear();
    } else if (paint->paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL ||
               paint->paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE) {
        // A marker in the defs section will result in ending up here.
        // std::cerr << "NRStyleData::Paint::set: Double" << std::endl;
    } else {
        g_assert_not_reached();
    }
}

NRStyleData::NRStyleData()
    : fill()
    , stroke()
    , stroke_width(0.0)
    , hairline(false)
    , miter_limit(0.0)
    , dash_offset(0.0)
    , fill_rule(CAIRO_FILL_RULE_EVEN_ODD)
    , line_cap(CAIRO_LINE_CAP_BUTT)
    , line_join(CAIRO_LINE_JOIN_MITER)
    , text_decoration_fill()
    , text_decoration_stroke()
    , text_decoration_stroke_width(0.0)
{
    paint_order_layer[0] = PAINT_ORDER_NORMAL;
}

bool NRStyleData::Paint::ditherable() const
{
    return type == PaintType::SERVER && server && server->ditherable();
}

NRStyleData::NRStyleData(SPStyle const *style, SPStyle const *context_style)
{
    // Handle 'context-fill' and 'context-stroke': Work in progress
    const SPIPaint *style_fill = &style->fill;
    if (style_fill->paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL) {
        if (context_style) {
            style_fill = &context_style->fill;
        } else {
            // A marker in the defs section will result in ending up here.
            //std::cerr << "NRStyleData::set: 'context-fill': 'context_style' is NULL" << std::endl;
        }
    } else if (style_fill->paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE) {
        if (context_style) {
            style_fill = &context_style->stroke;
        } else {
            //std::cerr << "NRStyleData::set: 'context-stroke': 'context_style' is NULL" << std::endl;
        }
    }

    auto const item = cast<SPItem>(style->object);
    bool const mask = item && item->isInMask();
    fill.set(style_fill, mask);
    fill.opacity = style->fill_opacity.as_double();

    switch (style->fill_rule.as_enum()) {
        case SP_WIND_RULE_EVENODD:
            fill_rule = CAIRO_FILL_RULE_EVEN_ODD;
            break;
        case SP_WIND_RULE_NONZERO:
            fill_rule = CAIRO_FILL_RULE_WINDING;
            break;
        default:
            g_assert_not_reached();
    }

    const SPIPaint *style_stroke = &style->stroke;
    if (style_stroke->paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL) {
        if (context_style) {
            style_stroke = &context_style->fill;
        } else {
            //std::cerr << "NRStyleData::set: 'context-fill': 'context_style' is NULL" << std::endl;
        }
    } else if (style_stroke->paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE) {
        if (context_style) {
            style_stroke = &context_style->stroke;
        } else {
            //std::cerr << "NRStyleData::set: 'context-stroke': 'context_style' is NULL" << std::endl;
        }
    }

    stroke.set(style_stroke, mask);
    stroke.opacity = style->stroke_opacity.as_double();
    stroke_width = style->stroke_width.as_double();
    hairline = style->stroke_extensions.hairline;
    switch (style->stroke_linecap.as_enum()) {
        case SP_STROKE_LINECAP_ROUND:
            line_cap = CAIRO_LINE_CAP_ROUND;
            break;
        case SP_STROKE_LINECAP_SQUARE:
            line_cap = CAIRO_LINE_CAP_SQUARE;
            break;
        case SP_STROKE_LINECAP_BUTT:
            line_cap = CAIRO_LINE_CAP_BUTT;
            break;
        default:
            g_assert_not_reached();
    }
    switch (style->stroke_linejoin.as_enum()) {
        case SP_STROKE_LINEJOIN_ROUND:
            line_join = CAIRO_LINE_JOIN_ROUND;
            break;
        case SP_STROKE_LINEJOIN_BEVEL:
            line_join = CAIRO_LINE_JOIN_BEVEL;
            break;
        case SP_STROKE_LINEJOIN_MITER:
            line_join = CAIRO_LINE_JOIN_MITER;
            break;
        default:
            g_assert_not_reached();
    }
    miter_limit = style->stroke_miterlimit.as_double();

    int const n_dash = style->stroke_dasharray.values.size();
    if (n_dash > 0 && style->stroke_dasharray.is_valid()) {
        dash_offset = style->stroke_dashoffset.as_double();
        dash.resize(n_dash);
        for (int i = 0; i < n_dash; ++i) {
            dash[i] = style->stroke_dasharray.values[i].as_double();
        }
    }

    for (int i = 0; i < PAINT_ORDER_LAYERS; ++i) {
        switch (style->paint_order.layer[i]) {
            case SP_CSS_PAINT_ORDER_NORMAL:
                paint_order_layer[i]=PAINT_ORDER_NORMAL;
                break;
            case SP_CSS_PAINT_ORDER_FILL:
                paint_order_layer[i]=PAINT_ORDER_FILL;
                break;
            case SP_CSS_PAINT_ORDER_STROKE:
                paint_order_layer[i]=PAINT_ORDER_STROKE;
                break;
            case SP_CSS_PAINT_ORDER_MARKER:
                paint_order_layer[i]=PAINT_ORDER_MARKER;
                break;
        }
    }

    /* FIXME
       The meaning of text-decoration-color in CSS3 for SVG is ambiguous (2014-05-06).  Set
       it for fill, for stroke, for both?  Both would seem like the obvious choice but what happens
       is that for text which is just fill (very common) it makes the lines fatter because it
       enables stroke on the decorations when it wasn't present on the text.  That contradicts the
       usual behavior where the text and decorations by default have the same fill/stroke.

       The behavior here is that if color is defined it is applied to text_decoration_fill/stroke
       ONLY if the corresponding fill/stroke is also present.

       Hopefully the standard will be clarified to resolve this issue.
    */

    // Unless explicitly set on an element, text decoration is inherited from
    // closest ancestor where 'text-decoration' was set. That is, setting
    // 'text-decoration' on an ancestor fixes the fill and stroke of the
    // decoration to the fill and stroke values of that ancestor.
    auto style_td = style;
    if (style->text_decoration.style_td) style_td = style->text_decoration.style_td;
    text_decoration_fill.opacity = style_td->fill_opacity.as_double();
    text_decoration_stroke.opacity = style_td->stroke_opacity.as_double();
    text_decoration_stroke_width = style_td->stroke_width.as_double();

    // Priority is given in order:
    //   * text_decoration_fill
    //   * text_decoration_color (only if fill set)
    //   * fill
    if (style_td->text_decoration_fill.set) {
        text_decoration_fill.set(&(style_td->text_decoration_fill));
    } else if (style_td->text_decoration_color.set) {
        if(style->fill.isPaintserver() || style->fill.isColor()) {
            // SVG sets color specifically
            text_decoration_fill.set(style->text_decoration_color.getColor());
        } else {
            // No decoration fill because no text fill
            text_decoration_fill.clear();
        }
    } else {
        // Pick color/pattern from text
        text_decoration_fill.set(&style_td->fill);
    }

    if (style_td->text_decoration_stroke.set) {
        text_decoration_stroke.set(&style_td->text_decoration_stroke);
    } else if (style_td->text_decoration_color.set) {
        if(style->stroke.isPaintserver() || style->stroke.isColor()) {
            // SVG sets color specifically
            text_decoration_stroke.set(style->text_decoration_color.getColor());
        } else {
            // No decoration stroke because no text stroke
            text_decoration_stroke.clear();
        }
    } else {
        // Pick color/pattern from text
        text_decoration_stroke.set(&style_td->stroke);
    }

    text_direction = style->direction.as_enum();
}

auto NRStyle::preparePaint(Inkscape::DrawingContext &dc, Inkscape::RenderContext &rc, Geom::IntRect const &area, Geom::OptRect const &paintbox, Inkscape::DrawingPattern const *pattern, NRStyleData::Paint const &paint, CachedPattern const &cp) const -> CairoPatternUniqPtr
{
    if (paint.type == NRStyleData::PaintType::SERVER && pattern) {
        // If a DrawingPattern, then always regenerate the pattern, because it may depend on 'area'.
        // Even if not, regenerating the pattern is a no-op because DrawingPattern has a cache.
        return CairoPatternUniqPtr(pattern->renderPattern(rc, area, paint.opacity, dc.surface()->device_scale()));
    }

    // Otherwise, init or re-use cached pattern.
    cp.inited.init([&] {
        // Handle remaining non-DrawingPattern cases.
        switch (paint.type) {
            case NRStyleData::PaintType::SERVER:
                if (paint.spot && _spot_preview != SpotPreview::Normal) {
                    auto const &rgb = _spot_preview == SpotPreview::Definition ? paint.spot->definition : paint.spot->process;
                    cp.pattern = CairoPatternUniqPtr(cairo_pattern_create_rgba(rgb[0], rgb[1], rgb[2],
                                                                               paint.spot->opacity * paint.opacity));
                } else if (paint.server) {
                    cp.pattern = CairoPatternUniqPtr(paint.server->create_pattern(dc.raw(), paintbox, paint.opacity));
                    ink_cairo_pattern_set_dither(cp.pattern.get(), rc.dithering && paint.server->ditherable());
                } else {
                    std::cerr << "Null pattern detected" << std::endl;
                    cp.pattern = CairoPatternUniqPtr(cairo_pattern_create_rgba(0, 0, 0, 0));
                }
                break;
            case NRStyleData::PaintType::COLOR: {
                cp.pattern = CairoPatternUniqPtr(ink_cairo_pattern_create(paint.color->withOpacity(paint.opacity)));
                break;
            }
            default:
                cp.pattern.reset();
                break;
        }
    });

    return copy(cp.pattern);
}

void NRStyle::set(NRStyleData &&data_)
{
    data = std::move(data_);
    invalidate();
}

auto NRStyle::prepareFill(Inkscape::DrawingContext &dc, Inkscape::RenderContext &rc, Geom::IntRect const &area, Geom::OptRect const &paintbox, Inkscape::DrawingPattern const *pattern) const -> CairoPatternUniqPtr
{
    return preparePaint(dc, rc, area, paintbox, pattern, data.fill, fill_pattern);
}

auto NRStyle::prepareStroke(Inkscape::DrawingContext &dc, Inkscape::RenderContext &rc, Geom::IntRect const &area, Geom::OptRect const &paintbox, Inkscape::DrawingPattern const *pattern) const -> CairoPatternUniqPtr
{
    return preparePaint(dc, rc, area, paintbox, pattern, data.stroke, stroke_pattern);
}

auto NRStyle::prepareTextDecorationFill(Inkscape::DrawingContext &dc, Inkscape::RenderContext &rc, Geom::IntRect const &area, Geom::OptRect const &paintbox, Inkscape::DrawingPattern const *pattern) const -> CairoPatternUniqPtr
{
    return preparePaint(dc, rc, area, paintbox, pattern, data.text_decoration_fill, text_decoration_fill_pattern);
}

auto NRStyle::prepareTextDecorationStroke(Inkscape::DrawingContext &dc, Inkscape::RenderContext &rc, Geom::IntRect const &area, Geom::OptRect const &paintbox, Inkscape::DrawingPattern const *pattern) const -> CairoPatternUniqPtr
{
    return preparePaint(dc, rc, area, paintbox, pattern, data.text_decoration_stroke, text_decoration_stroke_pattern);
}

void NRStyle::applyFill(Inkscape::DrawingContext &dc, CairoPatternUniqPtr const &cp) const
{
    dc.setSource(cp.get());
    dc.setFillRule(data.fill_rule);
}

void NRStyle::applyTextDecorationFill(Inkscape::DrawingContext &dc, CairoPatternUniqPtr const &cp) const
{
    dc.setSource(cp.get());
    // Fill rule does not matter, no intersections.
}

void NRStyle::applyStroke(Inkscape::DrawingContext &dc, CairoPatternUniqPtr const &cp, double expansion) const
{
    dc.setSource(cp.get());
    if (data.hairline) {
        dc.setHairline();
    } else {
        dc.setLineWidth(data.stroke_width * expansion);
    }
    dc.setLineCap(data.line_cap);
    dc.setLineJoin(data.line_join);
    dc.setMiterLimit(data.miter_limit);
}

void NRStyle::strokePreserve(DrawingContext &dc, double dash_expansion, double offset_expansion) const
{
    auto const offset = data.dash_offset * offset_expansion;
    if (dash_expansion == 1.0 || data.dash.empty()) {
        stroke_with_dashes(dc.raw(), data.dash, offset, true);
    } else {
        auto dash = data.dash;
        for (auto &value : dash) value *= dash_expansion;
        stroke_with_dashes(dc.raw(), dash, offset, true);
    }
}

void NRStyle::applyTextDecorationStroke(Inkscape::DrawingContext &dc, CairoPatternUniqPtr const &cp) const
{
    dc.setSource(cp.get());
    if (data.hairline) {
        dc.setHairline();
    } else {
        dc.setLineWidth(data.text_decoration_stroke_width);
    }
    dc.setLineCap(CAIRO_LINE_CAP_BUTT);
    dc.setLineJoin(CAIRO_LINE_JOIN_MITER);
    dc.setMiterLimit(data.miter_limit);
    dc.setDash({}, 0.0);
}

void NRStyle::invalidate()
{
    // force pattern update
    fill_pattern.reset();
    stroke_pattern.reset();
    text_decoration_fill_pattern.reset();
    text_decoration_stroke_pattern.reset();
}

} // namespace Inkscape

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :
