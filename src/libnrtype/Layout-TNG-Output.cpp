// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Inkscape::Text::Layout - text layout engine output functions
 *
 * Authors:
 *   Richard Hughes <cyreve@users.sf.net>
 *
 * Copyright (C) 2005 Richard Hughes
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "Layout-TNG.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <pango/pango-font.h>
#include <2geom/bezier-curve.h>
#include <2geom/elliptical-arc.h>
#include "style-attachments.h"
#include "text-paint.h"
#include "text-editing.h"
#include "colors/ink/paint-resolver.h"
#include "display/drawing-text.h"
#include "helper/geom.h"
#include "helper/geom-pathstroke.h"
#include "print.h"
#include "extension/print.h"
#include "object/even-stroke.h"
#include "object/sp-clippath.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-textpath.h"
#include "object/sp-use.h"
#include "livarot/Path.h"
#include "livarot/path-description.h"
#include "font-instance.h"
#include "extension/internal/cairo-render-context.h"
#include "path/path-curve.h"
#include "libnrtype/font-factory.h"
#include "util-string/symbol-convert.h"
#include "style-text.h"

using Inkscape::Extension::Internal::CairoRenderContext;
using Inkscape::Extension::Internal::CairoGlyphRun;

namespace Inkscape {
namespace Text {

bool span_visible(Layout::InputStreamTextSource const &source)
{
    // Visibility is inherited. An explicitly visible child overrides it.
    return source.style && source.style->visibility.computed == SP_CSS_VISIBILITY_VISIBLE &&
           source.style->display.computed != SP_CSS_DISPLAY_NONE;
}

SpanPaint span_paint(Layout::InputStreamTextSource const &source)
{
    if (!span_visible(source)) return SpanPaint::Hidden;
    // Opacity applies to a subtree. A child cannot undo zero on its parent.
    // Higher ancestors and effects are handled by the item's own drawing tree.
    auto paint = SpanPaint::Visible;
    for (auto style = source.style; style; ) {
        if (!style->opacity.value || style->display.computed == SP_CSS_DISPLAY_NONE) return SpanPaint::Hidden;
        auto const *node = style->object;
        if (!node || !node->parent || is_top_level_text_object(node)) break;
        if (style->opacity.value < SP_SCALE24_MAX) paint = SpanPaint::PartialOpacity;
        style = node->parent->style;
    }
    return paint;
}

bool span_paints(Layout::InputStreamTextSource const &source)
{
    return span_paint(source) != SpanPaint::Hidden;
}

std::vector<SPObject const *> span_opacity_groups(SPStyle const &style)
{
    std::vector<SPObject const *> groups;
    for (auto node = style.object; node && node->parent && !is_top_level_text_object(node); node = node->parent) {
        if (node->style && node->style->opacity.value && node->style->opacity.value < SP_SCALE24_MAX) {
            groups.push_back(node);
        }
    }
    std::ranges::reverse(groups);
    return groups;
}

static auto glyphs_of_span(Layout const &layout, Layout::Span const &span)
{
    // Glyphs stay in span order even on bidirectional lines.
    return std::ranges::equal_range(layout.glyphs(), &span, {}, [&](Layout::Glyph const &glyph) {
        return &glyph.span(&layout);
    });
}

static bool has_span_paint(SPStyle const &style, auto const &visible)
{
    return (style.fill_opacity.value && visible(style.fill)) ||
           (style.stroke_opacity.value && (style.stroke_extensions.hairline || style.stroke_width.computed >= 1e-9) &&
            visible(style.stroke));
}

bool span_has_ink(Layout const &layout, unsigned index)
{
    auto const &span = layout.spans()[index];
    auto const src = dynamic_cast<Layout::InputStreamTextSource const *>(layout.input_stream()[span.in_input_stream_item]);
    if (!src || !span_paints(*src) || span.line(&layout).hidden) return false;
    auto const visible = [](SPIPaint const &paint) {
        return !paint.isNone() && (!paint.isColor() || paint.getColor().getOpacity() > 0);
    };
    // A coloured space has an advance but no ink of its own. It can
    // still carry an independently painted underline.
    if (has_span_paint(*src->style, visible)) {
        if (std::ranges::any_of(glyphs_of_span(layout, span), [&](auto const &glyph) {
            if (glyph.hidden || glyph.glyph == PANGO_GLYPH_EMPTY) return false;
            return std::ranges::any_of(glyph.characters(&layout), [](gunichar c) {
                return !g_unichar_isspace(c) && !g_unichar_iscntrl(c);
            });
        })) return true;
    }
    auto const lines = layout.decoration(index);
    return (!lines.under.empty() || !lines.over.empty()) && has_span_paint(*Layout::decorationStyle(*src->style), visible);
}

static bool curved_text_path(SPObject const &node)
{
    auto const path = cast<SPTextPath>(&node);
    if (!path || !path->originalPath) return false;
    auto const &commands = path->originalPath->descr_cmd;
    return commands.size() > 2 || (commands.size() == 2 && commands[1]->getType() != descr_lineto);
}

bool has_curved_text_path(SPObject const &text)
{
    return std::ranges::any_of(text.children, curved_text_path);
}

bool missing_path_decoration(Layout const &layout, unsigned index, Layout::Decoration const *drawn)
{
    auto const &span = layout.spans()[index];
    auto const src = dynamic_cast<Layout::InputStreamTextSource const *>(layout.input_stream()[span.in_input_stream_item]);
    if (!src || !src->style || !span.font) return false;
    auto const &style = *src->style;
    auto const &request = style.text_decoration_line;
    if (!(request.underline || request.line_through) || span.line(&layout).hidden || !span_paints(*src)) return false;
    auto const missing = [&](Layout::Decoration const &lines) {
        return (request.underline && lines.under.empty()) || (request.line_through && lines.over.empty());
    };
    if (drawn && !missing(*drawn)) return false;

    bool curved = false;
    SPStyle const *context = nullptr;
    for (auto node = style.object; node; node = node->parent) {
        if (is<SPClipPath>(node) || is<SPMask>(node) || is<SPMarker>(node)) return false;
        if (node->style && (!node->style->opacity.value || node->style->display.computed == SP_CSS_DISPLAY_NONE)) {
            return false;
        }
        if (curved_text_path(*node)) curved = true;
        if (!context && is<SPUse>(node)) context = node->style;
    }
    if (!curved) return false;
    // Fit-to-path hides out-of-bracket glyphs individually. A span may
    // cover only the discarded suffix, even on an otherwise visible line.
    if (std::ranges::none_of(glyphs_of_span(layout, span), [](auto const &g) {
        return !g.hidden && g.glyph != PANGO_GLYPH_EMPTY && g.advance > 0;
    })) return false;

    // Judge the decoration's own paint, including a coloured line on
    // unfilled letters. Do not assume a paint server carries visible ink.
    auto const solid = [context](SPIPaint const &paint) {
        auto ink = &paint;
        if (paint.isContext()) {
            if (!context) return false;
            ink = paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL
                ? static_cast<SPIPaint const *>(&context->fill) : &context->stroke;
        }
        return ink->isColor() && ink->getColor().getOpacity() > 0;
    };
    if (!has_span_paint(*Layout::decorationStyle(style), solid)) return false;
    return drawn || missing(layout.decoration(index));
}

namespace {

// Group collinear commands before cutting the run. Keep distances in the
// same units as the layout's span advances and cap positions.
struct DecorationPolyline
{
    struct Leg {
        Geom::Point start, axis;
        double distance;
    };
    std::array<Leg, 32> legs{};
    unsigned count = 0;
    double length = 0;
    double font_size = 0;

    // The cap and glyph coordinates are floats. Account for rounding
    // across a large page and far along a path, up to a thousandth of an em.
    double tolerance(double scale) const
    {
        double const minimum = std::min(1e-4, font_size * 1e-5);
        return std::clamp(2 * std::numeric_limits<float>::epsilon() * scale, minimum, font_size * 1e-3);
    }

    // Zero is never a joint. Two very close joints cannot share a cap.
    unsigned joint_at(double distance) const
    {
        unsigned result = 0;
        for (unsigned i = 1; i < count; ++i) {
            auto const d = legs[i].distance;
            if (!Geom::are_near(distance, d, tolerance(d))) continue;
            if (result) return 0;
            result = i;
        }
        return result;
    }

    unsigned between(Layout::Span const &left, Layout::Span const &right) const
    {
        auto const i = joint_at(left.x_end);
        if (!i || i != joint_at(right.x_start) || !(left.x_start >= 0 && right.x_end <= length &&
            left.x_start < legs[i].distance && right.x_end > legs[i].distance)) return 0;
        return i;
    }

    Geom::Point point(double distance) const
    {
        unsigned i = 0;
        while (i + 1 < count && distance >= legs[i + 1].distance) ++i;
        return legs[i].start + legs[i].axis * (distance - legs[i].distance);
    }

    Geom::Path portion(double from, double to) const
    {
        // A cut a few millionths past a fractional vertex would leave a
        // sliver too short to carry a miter. Give a cap at the vertex to
        // the leg occupied by the visible run.
        if (auto i = joint_at(from); i && to > legs[i].distance + tolerance(legs[i].distance)) {
            from = legs[i].distance;
        }
        if (auto i = joint_at(to); i && from < legs[i].distance - tolerance(legs[i].distance)) {
            to = legs[i].distance;
        }
        Geom::Path base{point(from)};
        for (unsigned i = 1; i < count; ++i) {
            if (from < legs[i].distance && legs[i].distance < to) base.appendNew<Geom::LineSegment>(legs[i].start);
        }
        base.appendNew<Geom::LineSegment>(point(to));
        return base;
    }

    // A glyph crossing another joint follows its advance chord. Check the
    // actual origin and rotation just as on a single straight leg.
    bool follows(Layout const &layout, Layout::Glyph const &glyph, double x, bool implicit_rotation) const
    {
        auto const chord = point(x + glyph.advance) - point(x);
        auto const width = chord.length();
        if (!(width > Geom::EPSILON)) return false;
        auto const axis = chord / width;
        auto const centre = point(x + glyph.advance / 2);
        auto const allowance = tolerance(std::max({x, std::abs(centre.x()), std::abs(centre.y())}));
        auto const drawn = Geom::Point(std::cos(glyph.rotation), std::sin(glyph.rotation));
        if (!Geom::are_near(drawn, axis, 1e-6)) {
            // fitToPathAlign rotates before storing the fitted span start
            // as a float. A rounded cap can put a sliver of the advance
            // onto the next leg. Try the same advance ending or starting
            // exactly at the joint, keeping the strict rotation check.
            if (!implicit_rotation) return false;
            auto const start = joint_at(x);
            auto const end = joint_at(x + glyph.advance);
            if (!start && !end) return false;
            auto const left = start ? legs[start].start : point(legs[end].distance - glyph.advance);
            auto const right = end ? legs[end].start : point(legs[start].distance + glyph.advance);
            auto const length = Geom::distance(left, right);
            if (!(length > Geom::EPSILON) || !Geom::are_near(drawn, (right - left) / length, 1e-6)) return false;
        }
        return Geom::are_near(glyph.transform(layout).translation(), centre - axis * (glyph.advance / 2), allowance);
    }
};

std::optional<DecorationPolyline> decoration_polyline(std::vector<PathDescr *> const &commands, double font_size)
{
    DecorationPolyline path;
    if (commands.size() < 3 || commands.size() > path.legs.size() + 1 || !(font_size > 0)) return {};
    auto const start = dynamic_cast<PathDescrMoveTo const *>(commands.front());
    if (!start) return {};
    path.font_size = font_size;
    auto point = start->p;
    for (unsigned i = 1; i < commands.size(); ++i) {
        auto const line = dynamic_cast<PathDescrLineTo const *>(commands[i]);
        if (!line) return {};
        if (line->p == point) continue;
        auto const delta = line->p - point;
        auto const length = delta.length();
        auto const end = path.length + length;
        if (!(length > Geom::EPSILON && end > path.length && std::isfinite(end))) return {};
        auto const axis = delta / length;
        if (!path.count || !Geom::are_near(path.legs[path.count - 1].axis, axis, 1e-12)) {
            path.legs[path.count++] = {point, axis, path.length};
        }
        path.length = end;
        point = line->p;
    }
    if (path.count < 2) return {};
    return path;
}

// Apply the same positioning checks both to joining an inherited line
// and reporting a gap between independent lines. Joining also requires
// each advance to have an unambiguous character at its start.
bool plain_decorated_span(Layout const &layout, Layout::Span const &s, Layout::InputStreamTextSource const &src,
                          DecorationPolyline const &path, std::vector<Layout::Character> const *characters = nullptr)
{
    auto const &line = src.style->text_decoration_line;
    auto const &pattern = src.style->text_decoration_style;
    if (s.direction != Layout::LEFT_TO_RIGHT || s.block_progression != Layout::TOP_TO_BOTTOM ||
        s.y_offset || s.baseline_shift || src.position_shift || src.style->baseline_shift.computed ||
        span_paint(src) != SpanPaint::Visible || pattern.isdouble || pattern.dotted || pattern.dashed ||
        pattern.wavy || line.overline || line.blink) return false;
    auto const glyphs = glyphs_of_span(layout, s);
    if (glyphs.empty() || glyphs.size() > 4096) return false;
    double x = s.x_start;
    for (auto const &g : glyphs) {
        if (g.hidden || !(g.advance > 0) || g.vertical_scale != 1 ||
            !path.follows(layout, g, x, src.rotate.empty())) return false;
        if (characters) {
            auto const &c = (*characters)[g.in_character];
            if (c.in_glyph != &g - layout.glyphs().data() ||
                !Geom::are_near(double(s.x_start) + c.x, x, path.tolerance(x))) return false;
        } else if (g.glyph == PANGO_GLYPH_EMPTY) {
            return false;
        }
        x += g.advance;
    }
    return Geom::are_near(x, s.x_end, path.tolerance(x));
}

} // namespace

bool path_decoration_gap(Layout const &layout, unsigned index)
{
    auto const &spans = layout.spans();
    if (index >= spans.size() || index + 1 >= spans.size()) return false;
    auto const &first = spans[index];
    auto const &last = spans[index + 1];
    if (!first.font || first.font != last.font || first.font_size != last.font_size ||
        first.in_chunk != last.in_chunk || first.line(&layout).hidden ||
        first.line_height.getTypoAscent() != last.line_height.getTypoAscent() ||
        first.line_height.getTypoDescent() != last.line_height.getTypoDescent()) return false;

    auto const source = [&](Layout::Span const &s) {
        return dynamic_cast<Layout::InputStreamTextSource const *>(layout.input_stream()[s.in_input_stream_item]);
    };
    auto const a = source(first), b = source(last);
    if (!a || !b || !a->style || !b->style ||
        !a->style->text_decoration.style_td || !b->style->text_decoration.style_td ||
        a->style->text_decoration.style_td == b->style->text_decoration.style_td ||
        a->style->font_size.computed != b->style->font_size.computed) return false;
    auto const &request = a->style->text_decoration_line;
    auto const &next = b->style->text_decoration_line;
    if (!(request.underline || request.line_through) || request.underline != next.underline ||
        request.line_through != next.line_through) return false;

    // Restrict this check to a plain, visible pair on the same open path.
    auto const owner = [](SPStyle const &style) -> SPTextPath const * {
        SPTextPath const *path = nullptr;
        for (auto node = style.object; node; node = node->parent) {
            if (is<SPClipPath>(node) || is<SPMask>(node) || is<SPMarker>(node)) return nullptr;
            if (node->style && (node->style->opacity.value != SP_SCALE24_MAX ||
                                node->style->display.computed == SP_CSS_DISPLAY_NONE)) return nullptr;
            if (auto item = cast<SPItem>(node)) {
                if (item->getClipObject() || item->getMaskObject() || item->isFiltered()) return nullptr;
            }
            if (auto tp = cast<SPTextPath>(node)) path = tp;
        }
        return path;
    };
    auto const path = owner(*a->style);
    if (!path || !path->originalPath || path != owner(*b->style)) return false;
    auto const poly = decoration_polyline(path->originalPath->descr_cmd, first.font_size);
    if (!poly) return false;
    auto const i = poly->between(first, last);
    if (!i) return false;
    auto const joint = poly->legs[i].start;
    auto const tolerance = poly->tolerance(poly->legs[i].distance);
    auto const u = poly->legs[i - 1].axis, v = poly->legs[i].axis;
    if (!(Geom::dot(u, v) >= 0) || Geom::are_near(u, v, 1e-7)) return false;

    auto const eligible = [&](Layout::Span const &s, Layout::InputStreamTextSource const &src) {
        if (!plain_decorated_span(layout, s, src, *poly)) return false;
        auto const paint = Layout::decorationStyle(*src.style);
        return paint->stroke.isNone() && paint->fill.isColor() && paint->fill.getColor().getOpacity() == 1 &&
               paint->fill_opacity.value == SP_SCALE24_MAX;
    };
    if (!eligible(first, *a) || !eligible(last, *b)) return false;

    // Project both filled outlines onto the average tangent. They must lie
    // strictly on opposite sides of the bend. Inside a turn the caps can overlap.
    auto const apart = [&](Geom::PathVector const &lines, Geom::Point direction) {
        if (lines.size() != 1 || lines.front().empty() || !lines.front().closed()) return false;
        for (auto const &edge : lines.front()) {
            if (!edge.isLineSegment() || !(Geom::dot(edge.initialPoint() - joint, direction) > tolerance) ||
                !(Geom::dot(edge.finalPoint() - joint, direction) > tolerance)) return false;
        }
        return true;
    };
    auto const left = layout.decoration(index);
    auto const right = layout.decoration(index + 1);
    auto const axis = (u + v) / (u + v).length();
    return (request.underline && apart(left.under, -axis) && apart(right.under, axis)) ||
           (request.line_through && apart(left.over, -axis) && apart(right.over, axis));
}

bool simple_span_opacity(Layout const &layout)
{
    auto const source_of = [&](auto const &span) {
        return dynamic_cast<Layout::InputStreamTextSource const *>(layout.input_stream()[span.in_input_stream_item]);
    };
    if (!std::ranges::any_of(layout.spans(), [&](auto const &span) {
        auto const src = source_of(span);
        return src && span.font && !span.line(&layout).hidden && span_paint(*src) == SpanPaint::PartialOpacity;
    })) return false;

    // Only group stories for which the live PDF, outlined PDF and canvas
    // can all paint the same spans. In particular a sibling with overprint
    // can require two passes over an entire line.
    auto const solid = [](SPStyle const &style, SPObject const *carrier) {
        auto flat = [carrier](SPIPaint const &paint) {
            if (!paint.isContext()) return paint.isNone() || paint.isColor();
            // On unlink a clone's context paint becomes an ordinary solid.
            // Use the same eligibility while this is still a live instance.
            for (auto p = carrier; p; p = p->parent) {
                if (!is<SPUse>(p)) continue;
                if (!p->style) return false;
                auto const &from = paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL
                                 ? static_cast<SPIPaint const &>(p->style->fill) : p->style->stroke;
                return !from.isContext() && from.isColor();
            }
            return false;
        };
        return flat(style.fill) && flat(style.stroke);
    };
    bool checked_root = false;
    for (auto const &span : layout.spans()) {
        auto const src = source_of(span);
        if (!src || span.line(&layout).hidden || !span_paints(*src) || !src->text_length) continue;
        auto const &style = *src->style;
        if (!style.object || !solid(style, style.object) || (span.font && span.font->FontHasSVG())) return false;
        auto const &lines = style.text_decoration_line;
        if ((lines.underline || lines.overline || lines.line_through || lines.blink) &&
            !solid(*Layout::decorationStyle(style), style.object)) return false;
        auto const flags = Ink::PaintResolver::instance_overprint(*style.object);
        if (flags.fill || flags.stroke || !flags.unknown.empty()) return false;
        for (auto node = style.object; node; node = node->parent) {
            if (node->style && (node->style->getFilter() || node->style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL)) {
                return false;
            }
            if (!is_top_level_text_object(node)) continue;
            if (!checked_root) {
                for (auto p = node->parent; p; p = p->parent) {
                    if (is<SPClipPath>(p) || is<SPMask>(p) || is<SPMarker>(p)) return false;
                }
                checked_root = true;
            }
            break;
        }
    }
    return checked_root;
}

bool span_outlines(Layout::InputStreamTextSource const &source)
{
    if (span_paints(source)) return true;
    if (!span_visible(source)) return false;
    for (auto node = source.style->object; node; node = node->parent) {
        if (is<SPClipPath>(node)) return true;
    }
    return false;
}

/*
 dx array (character widths) and
 ky (vertical kerning for entire span)
 rtl (+1 for LTR, -1 RTL)

 are smuggled through to the EMF (ignored by others) as:
    text<nul>N w1 w2 w3 ...wN<nul>y1 y2 y3 .. yN<nul><nul>
 The ndx, widths, y kern, and rtl are all 7 characters wide.  ndx and rtl are ints, the widths and ky are
    formatted as ' 6f'.
*/
char *smuggle_adxkyrtl_in(const char *string, int ndx, float *adx, float ky, float rtl){
    int slen = strlen(string);
    /* holds:  string
               fake terminator         (one \0)
               Number of widths        (ndx)
               series of widths        (ndx entries)
               fake terminator         (one \0)
               y kern value            (one float)
               rtl value               (one float)
               real terminator         (two \0)
    */
    int newsize=slen + 1 + 7 + 7*ndx + 1 + 7 + 7 + 2;
    newsize = 8*((7 + newsize)/8);            // suppress valgrind messages if it is a multiple of 8 bytes???
    char *smuggle=(char *)malloc(newsize);
    strcpy(smuggle,string);                   // text to pass, includes the first fake terminator
    char *cptr = smuggle + slen + 1;          // immediately after the first fake terminator
    sprintf(cptr,"%07d",ndx);                 // number of widths to pass
    cptr+=7;                                  // advance over ndx
    for(int i=0; i<ndx ; i++){                // all the widths
       sprintf(cptr," %6f",adx[i]);
       cptr+=7;                               // advance over space + width
    }
    *cptr='\0';
    cptr++;                                   // second fake terminator
    sprintf(cptr," %6f",ky);                  // y kern for span
    cptr+=7;                                  // advance over space + ky
    sprintf(cptr," %6d",(int) rtl);           // rtl multiplier for span
    cptr+=7;                                  // advance over rtl
    *cptr++ = '\0';                           // Set the real terminators
    *cptr   = '\0';
    return(smuggle);
}

void Layout::_clearOutputObjects()
{
    _paragraphs.clear();
    _lines.clear();
    _chunks.clear();
    _spans.clear();
    _characters.clear();
    _glyphs.clear();
    _path_fitted = nullptr;
    _path_fitted_closed = false;
    _path_fitted_length = 0;
    _path_spacing.clear();
    _path_auto_requested = false;
    _path_spacing_height = 0;
}

double Layout::_wrapOnFittedPath(double offset, double from) const
{
    double const period = _path_spacing.empty() ? _path_fitted_length : _path_spacing.back().second;
    if (!_path_fitted_closed || period <= Geom::EPSILON) return offset;
    return offset - std::floor((offset - from) / period) * period;
}

namespace {
// Extrapolate beyond an open path so that the ordinary overflow test still hides text.
// A closed path maps whole turns before interpolation, including negative aligned starts.
double path_metric_lookup(std::vector<std::pair<double, double>> const &map, double x, bool inverse, bool closed)
{
    if (map.empty()) return x;
    auto from = [inverse](auto const &p) { return inverse ? p.second : p.first; };
    auto to = [inverse](auto const &p) { return inverse ? p.first : p.second; };
    double const period = from(map.back()), result_period = to(map.back());
    double turns = 0;
    if (closed && period > Geom::EPSILON) {
        turns = std::floor(x / period);
        x -= turns * period;
    }
    double y;
    if (x <= 0) y = x;
    else if (x >= period) y = result_period + x - period;
    else {
        auto const upper = std::upper_bound(map.begin(), map.end(), x,
                                           [&](double a, auto const &p) { return a < from(p); });
        auto const &a = *(upper - 1), &b = *upper;
        y = to(a) + (x - from(a)) * (to(b) - to(a)) / (from(b) - from(a));
    }
    return y + turns * result_period;
}
}

double Layout::_pathDistance(double metric) const
{
    return path_metric_lookup(_path_spacing, metric, true, _path_fitted_closed);
}

double Layout::_pathMetric(double distance) const
{
    return path_metric_lookup(_path_spacing, distance, false, _path_fitted_closed);
}

void Layout::_buildPathSpacing(Path const &path, double points_per_unit)
{
    _path_spacing.clear();
    _path_spacing_height = 0;
    if (_spans.empty() || !std::isfinite(points_per_unit) || points_per_unit <= 1e-9) return;
    auto const &first = _spans.front();
    if (!first.font) return;
    // Illustrator 29.2.1's cache is round(size * (1 + cap-height/em) / 2), in points.
    // It is the first run's font, not the largest font in a mixed-size story. Recompute
    // from the live font; never use stale source cache numbers after a type edit.
    double const height = std::round(first.font_size * (1 + first.font->GetCapHeight()) *
                                     points_per_unit / 2) / points_per_unit;
    if (!std::isfinite(height) || height <= 0 || height > 1e7 || _path_fitted_length <= Geom::EPSILON) return;
    auto const paths = path.MakePathVector();
    if (paths.size() != 1) return;
    auto const &geometry = paths[0];
    std::optional<Geom::Point> previous, initial;
    for (auto const &curve : geometry) {
        if (Geom::L2(curve.finalPoint() - curve.initialPoint()) < Geom::EPSILON && curve.isDegenerate()) continue;
        auto const a = curve.unitTangentAt(0), b = curve.unitTangentAt(1);
        if (Geom::L2(a) < 0.9 || Geom::L2(b) < 0.9 || (previous && Geom::L2(*previous - a) > 0.01)) return;
        if (!initial) initial = a;
        previous = b;
    }
    if (!previous || (_path_fitted_closed && initial && Geom::L2(*previous - *initial) > 0.01)) return;
    unsigned const steps = unsigned(std::clamp(std::ceil(_path_fitted_length / (height * 0.025)), 64.0, 8192.0));
    // Sample the endpoint directly: the polyline lookup can omit a request a few ulps
    // past its accumulated length. A complete circle must not lose its final sample.
    std::vector<double> distances(steps);
    for (unsigned i = 0; i < steps; ++i) distances[i] = _path_fitted_length * i / steps;
    int count = 0;
    auto &editable = const_cast<Path &>(path);
    auto *positions = editable.CurvilignToPosition(distances.size(), distances.data(), count);
    if (!positions || count != int(distances.size())) { g_free(positions); return; }
    double angle = 0, metric = 0;
    for (unsigned i = 0; i <= steps; ++i) {
        Geom::Point at, tangent;
        if (i == steps) tangent = *previous;
        else editable.PointAndTangentAt(positions[i].piece, positions[i].t, at, tangent);
        double const distance = i == steps ? _path_fitted_length : distances[i];
        double const next = std::atan2(tangent.y(), tangent.x());
        if (Geom::L2(tangent) < 0.9 || !std::isfinite(next)) { _path_spacing.clear(); break; }
        if (i) {
            double const turn = std::remainder(next - angle, 2 * M_PI);
            double const ds = distance - distances[i - 1];
            // Outward bends space at one fifth of the reference height, inward bends
            // at half. This is a bounded numerical approximation, not Adobe's engine.
            double const advance = ds + height * (turn >= 0 ? 0.2 : 0.5) * turn;
            if (std::abs(turn) > 0.15 || (turn < 0 && -height * turn > ds * 0.4) ||
                advance <= ds * 0.1 || !std::isfinite(advance)) {
                _path_spacing.clear();
                break; // Very tight inward bends are outside the qualified approximation.
            }
            metric += advance;
        }
        _path_spacing.emplace_back(distance, metric);
        angle = next;
    }
    g_free(positions);
    if (!_path_spacing.empty()) _path_spacing_height = height;
}

void Layout::FontMetrics::set(FontInstance const *font)
{
    if (font) {
        ascent      = font->GetTypoAscent();
        descent     = font->GetTypoDescent();
        xheight     = font->GetXHeight();
        ascent_max  = font->GetMaxAscent();
        descent_max = font->GetMaxDescent();
    }
}

void Layout::FontMetrics::max(FontMetrics const &other)
{
    if (other.ascent      > ascent      ) ascent      = other.ascent;
    if (other.descent     > descent     ) descent     = other.descent;
    if( other.xheight     > xheight     ) xheight     = other.xheight;
    if( other.ascent_max  > ascent_max  ) ascent_max  = other.ascent_max;
    if( other.descent_max > descent_max ) descent_max = other.descent_max;
}

void Layout::FontMetrics::computeEffective( const double &line_height_multiplier ) {
    double half_leading = 0.5 * (line_height_multiplier - 1.0) * emSize();
    ascent  += half_leading;
    descent += half_leading;
}

// TODO: Refactor this so it can work without passing layout around
Geom::Affine Layout::Glyph::transform(Layout const &layout) const
{
    Geom::Affine matrix;

    auto const &glyph_span = span(&layout);
    double r = rotation;
    if ( (glyph_span.block_progression == LEFT_TO_RIGHT || glyph_span.block_progression == RIGHT_TO_LEFT) &&
        orientation == ORIENTATION_SIDEWAYS ) {
        // Vertical sideways text
        r += M_PI/2.0;
    }
    double sin_rotation = sin(r);
    double cos_rotation = cos(r);
    matrix[0] = glyph_span.font_size * cos_rotation;
    matrix[1] = glyph_span.font_size * sin_rotation;
    matrix[2] = glyph_span.font_size * sin_rotation;
    matrix[3] = -glyph_span.font_size * cos_rotation * vertical_scale; // unscale vertically so the specified text height is preserved if lengthAdjust=spacingAndGlyphs
    if (glyph_span.block_progression == LEFT_TO_RIGHT || glyph_span.block_progression == RIGHT_TO_LEFT) {
        // Vertical text
        // This effectively swaps x for y which changes handedness of coordinate system. This is a bit strange
        // and not what one would expect but the compute code already reverses y so OK.
        matrix[4] = line(&layout).baseline_y + y;
        matrix[5] = chunk(&layout).left_x + x;
    } else {
        // Horizontal text
        matrix[4] = chunk(&layout).left_x + x;
        matrix[5] = line(&layout).baseline_y + y;
    }
    return matrix;
}

void Layout::_measureDecoration(unsigned i, SPITextDecorationData &data) const
{
    auto const &span = _spans[i];
    auto const line = _chunks[span.in_chunk].in_line;

    data.tspan_width = span.width();
    data.ascender    = span.line_height.getTypoAscent();
    data.descender   = span.line_height.getTypoDescent();

    data.tspan_line_start = i == 0                 || line != _chunks[_spans[i - 1].in_chunk].in_line;
    data.tspan_line_end   = i == _spans.size() - 1 || line != _chunks[_spans[i + 1].in_chunk].in_line;
    // PROOF: letter-spacing follows every letter, the last one too. A line drawn under or
    // through type stops at the line's last letter, as Illustrator draws it, not after
    // the spacing that follows it (or short of the letter when the spacing is negative).
    if (data.tspan_line_end && span.width() > 0) {
        auto style = static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item])->style;
        data.tspan_width = std::max(0.0, span.width() - style->letter_spacing.computed * getTextLengthMultiplierDue());
    }

    data.underline_thickness = data.underline_position = 0.0;
    data.line_through_thickness = data.line_through_position = 0.0;
    if (span.font) {
        span.font->FontDecoration(data.underline_position, data.underline_thickness,
                                  data.line_through_position, data.line_through_thickness);
    }
}

/**
 * One line of a text decoration, in the letters' units (one is the font size).
 *
 * @param extent The height of the line of type, which dots, dashes and waves are sized by.
 * @param xphase How far from the start of the line the span starts, so that they go on from span to span.
 */
static void add_decoration_line(Geom::PathVector &out, SPITextDecorationStyle const &style, double extent, double xphase,
                                double width, double y, double thickness)
{
    static constexpr auto wave = std::to_array({
        // clang-format off
        0.000000,  0.382499,  0.706825,  0.923651,   1.000000,  0.923651,  0.706825,  0.382499,
        0.000000, -0.382499, -0.706825, -0.923651,  -1.000000, -0.923651, -0.706825, -0.382499,
        // clang-format on
    });
    double const step = extent / 32.0;
    unsigned i = 15 & (unsigned)round(xphase / step); // xphase is >= 0.0

    // Both ends are moved to the nearest step.
    double const from = 0.0;
    double const to = step * round(width / step);
    auto bar = [&](double a, double b, double at) {
        out.push_back(Geom::Path(Geom::Rect(Geom::Point(a, at + thickness / 2.0), Geom::Point(b, at - thickness / 2.0))));
    };

    if (style.isdouble) {
        bar(from, to, y - extent / 12.0);
        bar(from, to, y + extent / 12.0);
    } else if (style.dotted || style.dashed) {
        // The marks and the gaps between them are as long as each other. A span can start in the
        // middle of either: that comes to 1 part in 16.
        int const mark = style.dotted ? 4 : 8;
        int const place = i % (2 * mark);
        double x = from;
        if (place >= mark) {
            x += step * (2 * mark - place);
            i = 0;
        } else {
            i = place;
        }
        for (; x < to; i = 0) {
            double const end = x + step * (mark - i);
            bar(x, std::min(end, to), y);
            x = end + step * mark;
        }
    } else if (style.wavy) {
        double const amp = extent / 10.0;
        double x = from;
        Geom::Path path(Geom::Point(x, y + thickness / 2.0 + amp * wave[i]));
        do {
            i = (i + 1) & 15;
            x += step;
            path.appendNew<Geom::LineSegment>(Geom::Point(x, y + thickness / 2.0 + amp * wave[i]));
        } while (x < to);
        path.appendNew<Geom::LineSegment>(Geom::Point(x, y - thickness / 2.0 + amp * wave[i]));
        do {
            i = (i - 1) & 15;
            x -= step;
            path.appendNew<Geom::LineSegment>(Geom::Point(x, y - thickness / 2.0 + amp * wave[i]));
        } while (x > from);
        path.close();
        out.push_back(std::move(path));
    } else { // Solid, also when it was not set for some reason.
        bar(from, to, y);
    }
}

namespace {

// Keep both sides of a decoration regular. A positive projection of the
// three Bézier derivative controls onto the chord bounds the speed below.
// |curvature| <= |acceleration| / speed², with the acceleration bounded by
// its two controls. A reversal, cusp or very tight bend stays undecorated.
bool regular_offset(Geom::CubicBezier const &curve, double distance, Geom::Point const *axis = nullptr)
{
    auto chord = curve[3] - curve[0];
    if (!(chord.length() > Geom::EPSILON)) return false;
    chord.normalize();
    auto const a = 3 * (curve[1] - curve[0]);
    auto const b = 3 * (curve[2] - curve[1]);
    auto const c = 3 * (curve[3] - curve[2]);
    // Open paths must also be monotone on a common axis.
    if (axis && !(Geom::dot(*axis, a) > 0 && Geom::dot(*axis, b) > 0 && Geom::dot(*axis, c) > 0)) return false;
    auto const speed = std::min({Geom::dot(chord, a), Geom::dot(chord, b), Geom::dot(chord, c)});
    auto const acceleration = 2 * std::max((b - a).length(), (c - b).length());
    return std::isfinite(speed) && speed > Geom::EPSILON && distance * acceleration < .9 * speed * speed;
}

// Convert arcs only after cutting in the same parameters as the glyphs.
std::optional<Geom::Path> smooth_baseline(Geom::Path const &portion, double tolerance, bool loop)
{
    Geom::Path base;
    for (auto const &curve : portion) {
        if (auto arc = dynamic_cast<Geom::EllipticalArc const *>(&curve)) {
            if (arc->isChord() || !std::isfinite(arc->sweepAngle())) return {};
            base.append(arc_to_cubics(*arc, M_PI / 4, tolerance));
        } else if (loop && curve.isLineSegment() && Geom::are_near(curve.initialPoint(), curve.finalPoint(), 1e-9)) {
            // A native ellipse can have a closing line the size of the
            // rounding error in sin(2 pi). Keep the Livarot indices intact
            // until after cutting, then join the cubics at the seam.
            if (!base.empty()) base.setFinal(curve.finalPoint());
        } else {
            base.append(curve);
        }
        if (base.size() > 64) return {};
    }
    if (base.empty()) return {};
    return base;
}

// A loop has no common forward axis. Instead require a smooth convex turn
// with enough room for the offset all the way round. The three derivative
// controls project forward on the chord (regular_offset). Ordered strictly
// by angle within that half-plane, they also give the derivative a single
// turning direction. One full turn rules out multiply traced loops.
bool convex_loop(Geom::Path const &base, double distance)
{
    if (!Geom::are_near(base.initialPoint(), base.finalPoint(), 1e-9)) return false;
    auto previous = base.back().unitTangentAt(1);
    double turn = 0;
    for (auto const &curve : base) {
        auto const cubic = dynamic_cast<Geom::CubicBezier const *>(&curve);
        if (!cubic || !regular_offset(*cubic, distance)) return false;
        auto const a = cubic->unitTangentAt(0);
        auto const b = (*cubic)[2] - (*cubic)[1];
        auto const c = cubic->unitTangentAt(1);
        if (!Geom::are_near(previous, a, 1e-7)) return false;
        auto const angle = std::atan2(Geom::cross(a, c), Geom::dot(a, c));
        if (!(angle * Geom::cross(a, b) > 0 && angle * Geom::cross(b, c) > 0) || angle * turn < 0) return false;
        turn += angle;
        previous = c;
    }
    return std::abs(std::abs(turn) - 2 * M_PI) < 1e-6;
}

// A textPath can inherit a shift from its text. Accept a single numeric
// declaration, leaving sub/superscripts and stacked shifts to the caller.
bool single_numeric_shift(SPStyle const &style)
{
    for (auto current = &style; current; ) {
        auto const *node = current->object;
        auto const *parent = node && node->parent ? node->parent->style : nullptr;
        auto const &shift = current->baseline_shift;
        if (shift.set && !shift.inherit) {
            return (shift.type == SP_BASELINE_SHIFT_LENGTH || shift.type == SP_BASELINE_SHIFT_PERCENTAGE) &&
                   (!parent || !parent->baseline_shift.computed);
        }
        if (!node || is_top_level_text_object(node)) break;
        current = parent;
    }
    return false;
}

struct SplitBend
{
    Geom::Path base;
    unsigned begin, end;
};

// A letter-colour change at a corner does not end a line inherited from
// the same parent. Qualify the whole chain so a middle span uses the same
// two miter cuts as its neighbours. Independently styled lines stay separate.
std::optional<SplitBend> split_bend(Layout const &layout, std::vector<Layout::Character> const &characters,
                                    unsigned index, DecorationPolyline const &path)
{
    auto const &spans = layout.spans();
    auto const &span = spans[index];
    if (!path.joint_at(span.x_start) && !path.joint_at(span.x_end)) return {};
    auto const source = [&](unsigned i) {
        return dynamic_cast<Layout::InputStreamTextSource const *>(layout.input_stream()[spans[i].in_input_stream_item]);
    };
    auto const origin = source(index);
    if (!origin || !origin->style || !origin->style->text_decoration.style_td) return {};
    auto const same_line = [&](unsigned i) {
        auto const src = source(i);
        return src && src->style && src->style->text_decoration.style_td == origin->style->text_decoration.style_td &&
               span.in_chunk == spans[i].in_chunk;
    };
    unsigned first = index, last = index;
    while (first && path.between(spans[first - 1], spans[first]) && same_line(first - 1)) {
        --first;
        if (last - first >= path.count) return {};
    }
    while (last + 1 < spans.size() && path.between(spans[last], spans[last + 1]) && same_line(last + 1)) {
        ++last;
        if (last - first >= path.count) return {};
    }
    if (first == last) return {};

    auto const &request = origin->style->text_decoration_line;
    auto const paint = Layout::decorationStyle(*origin->style);
    for (unsigned i = first; i <= last; ++i) {
        auto const &s = spans[i];
        auto const src = source(i);
        auto const &line = src->style->text_decoration_line;
        if (s.font != span.font || s.font_size != span.font_size ||
            s.line_height.getTypoAscent() != span.line_height.getTypoAscent() ||
            s.line_height.getTypoDescent() != span.line_height.getTypoDescent() ||
            src->style->font_size.computed != origin->style->font_size.computed ||
            line.underline != request.underline || line.line_through != request.line_through ||
            !plain_decorated_span(layout, s, *src, path, &characters)) return {};
        auto const style = Layout::decorationStyle(*src->style);
        if (!style->fill.isColor() || !paint->fill.isColor() || style->fill.getColor() != paint->fill.getColor() ||
            !style->stroke.isNone() || style->fill.getColor().getOpacity() != 1 ||
            style->fill_opacity.value != SP_SCALE24_MAX) return {};
    }

    auto base = path.portion(spans[first].x_start, spans[last].x_end);
    auto const count = static_cast<unsigned>(base.size());
    unsigned begin = 0, end = count, join = 1;
    for (unsigned i = first; i < last; ++i) {
        auto const vertex = path.between(spans[i], spans[i + 1]);
        if (!vertex || Geom::are_near(path.legs[vertex - 1].axis, path.legs[vertex].axis, 1e-7)) return {};
        while (join < count && base[join].initialPoint() != path.legs[vertex].start) ++join;
        if (join == count) return {};
        if (i == index) end = join;
        if (i + 1 == index) begin = join;
        ++join;
    }
    return SplitBend{std::move(base), begin, end};
}

// Intersect the two offsets at each joint. A miter projects to one
// unit on both normals, so each edge keeps its perpendicular distance.
void add_corner_line(Geom::PathVector &out, Geom::Path const &base, double offset, double width,
                     unsigned begin, unsigned end)
{
    if (!(width > Geom::EPSILON) || !std::isfinite(offset) || !std::isfinite(width)) return;
    auto const count = base.size();
    if (count < 2 || count > 32 || begin >= end || end > count) return;
    auto axis = base.finalPoint() - base.initialPoint();
    if (!(axis.length() > Geom::EPSILON)) return;
    axis.normalize();
    std::array<Geom::Point, 33> a, b;
    auto const edge = [&](unsigned i, Geom::Point point, Geom::Point normal) {
        a[i] = point + normal * (offset - width / 2);
        b[i] = point + normal * (offset + width / 2);
    };
    auto const distance = std::abs(offset) + width / 2;
    double previous_reach = 0;
    auto u = base[0].unitTangentAt(0);
    edge(0, base.initialPoint(), Geom::rot90(u));
    for (unsigned i = 0; i < count; ++i) {
        auto const leg = base[i].finalPoint() - base[i].initialPoint();
        auto const length = leg.length();
        if (!(length > Geom::EPSILON && std::isfinite(length) && Geom::dot(axis, leg) > Geom::EPSILON)) return;
        bool const last = i + 1 == count;
        auto const v = last ? u : base[i + 1].unitTangentAt(0);
        auto const cosine = Geom::dot(u, v);
        if (!(cosine >= 0)) return; // Turn at most 90 degrees, miter length at most sqrt(2).
        auto const normal = last ? Geom::rot90(u) : Geom::rot90(u + v) / (1 + cosine);
        auto const reach = last ? 0. : distance * std::abs(Geom::dot(normal, u));
        if (!(previous_reach + reach + Geom::EPSILON < length)) return; // Clear both neighbours.
        edge(i + 1, base[i].finalPoint(), normal);
        previous_reach = reach;
        u = v;

        // Adjacent strips are strictly convex with a common edge and
        // the same winding. Separate non-neighbours by requiring the
        // complete cross-sections to advance along a common axis.
        for (auto j : {i, i + 1}) {
            auto const across = b[j] - a[j];
            auto const left = Geom::cross(a[i + 1] - a[i], across);
            auto const right = Geom::cross(b[i + 1] - b[i], across);
            if (!(left > 0 && right > 0 && std::isfinite(left + right))) return;
        }
        if (count > 2) {
            for (auto from : {a[i], b[i]}) {
                if (!(Geom::dot(axis, a[i + 1] - from) > Geom::EPSILON &&
                      Geom::dot(axis, b[i + 1] - from) > Geom::EPSILON)) return;
            }
        }
    }
    Geom::Path line{a[begin]};
    for (unsigned i = begin + 1; i <= end; ++i) line.appendNew<Geom::LineSegment>(a[i]);
    for (unsigned i = end + 1; i > begin; --i) line.appendNew<Geom::LineSegment>(b[i - 1]);
    line.close();
    out.push_back(std::move(line));
}

// The two parallel curves run along the actual baseline in its own direction.
// Close their ends with flat caps so an adjacent undecorated span stays clear.
void add_curved_line(Geom::PathVector &out, Geom::Path const &base, double offset, double width,
                     bool loop)
{
    if (!(width > Geom::EPSILON) || !std::isfinite(offset) || !std::isfinite(width)) return;
    auto axis = base.finalPoint() - base.initialPoint();
    if (!(axis.length() > Geom::EPSILON)) return;
    axis.normalize();
    auto const distance = std::abs(offset) + width / 2;
    std::optional<Geom::Point> previous;
    for (auto const &curve : base) {
        if (auto cubic = dynamic_cast<Geom::CubicBezier const *>(&curve)) {
            if (!regular_offset(*cubic, distance, loop ? nullptr : &axis)) return;
        } else if (loop || !curve.isLineSegment() ||
                   !(Geom::dot(axis, curve.finalPoint() - curve.initialPoint()) > Geom::EPSILON)) {
            return;
        }
        if (previous && !Geom::are_near(*previous, curve.unitTangentAt(0), 1e-7)) return;
        previous = curve.unitTangentAt(1);
    }
    auto side = [&](double d) {
        return d == 0 ? base : half_outline(base, d, 4, JOIN_BEVEL, width / 200);
    };
    auto line = side(offset - width / 2);
    auto const other = side(offset + width / 2);
    if (line.empty() || other.empty()) return;
    line.appendNew<Geom::LineSegment>(other.finalPoint());
    line.append(other.reversed());
    line.close();
    out.push_back(std::move(line));
}

} // namespace

Layout::Decoration Layout::decoration(unsigned span_index) const
{
    auto const &span = _spans[span_index];
    if (!span.font || _input_stream[span.in_input_stream_item]->Type() != TEXT_SOURCE || span.line(this).hidden) {
        return {};
    }
    auto const *source = static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]);
    if (!span_paints(*source)) return {};
    auto const &style = *source->style;
    auto const &lines = style.text_decoration_line;
    double const size = style.font_size.computed;
    if (!(lines.underline || lines.overline || lines.line_through || lines.blink) || size <= 1.0e-32) {
        return {};
    }

    SPITextDecorationData data{};
    _measureDecoration(span_index, data);
    double const extent = (data.ascender + data.descender) / size;
    double const underline = std::clamp(data.underline_thickness, extent / 30.0, extent / 10.0);
    double const through = std::clamp(data.line_through_thickness, extent / 30.0, extent / 10.0);
    if (underline <= 1.0e-32) return {};

    // An ordinary straight baseline still uses the full decoration styles below.
    if (_path_fitted && !(_path_fitted->descr_cmd.size() == 2 &&
                          _path_fitted->descr_cmd[1]->getType() == descr_lineto)) {
        auto const &commands = _path_fitted->descr_cmd;
        auto const &pattern = style.text_decoration_style;
        bool const loop = _path_fitted_closed;
        if (_path_auto_requested || commands.size() < 2 || commands.size() > 33 ||
            commands[0]->getType() != descr_moveto ||
            span.direction != LEFT_TO_RIGHT || span.block_progression != TOP_TO_BOTTOM ||
            span.baseline_shift || span.y_offset || _lines.size() != 1 ||
            pattern.isdouble || pattern.dotted || pattern.dashed || pattern.wavy ||
            !(lines.underline || lines.line_through)) return {};
        // Layout subtracts a positive baseline shift from the glyph's local y
        // before fitToPathAlign rotates it onto the normal of its advance.
        double const shift = -style.baseline_shift.computed;
        if (shift && (!std::isfinite(shift) || source->position_shift || !single_numeric_shift(style))) return {};
        // One MoveTo, one segment per command and an optional final Close.
        // Reject implicit closing chords and extra subpaths. This makes each
        // Livarot piece index exactly the 2geom curve index plus one.
        if (loop && (commands.back()->getType() != descr_close || !(_path_fitted_length > Geom::EPSILON))) return {};
        auto const segments = commands.size() - 1 - loop;
        for (unsigned i = 1; i <= segments; ++i) {
            auto const type = commands[i]->getType();
            if (type != descr_cubicto && type != descr_lineto && type != descr_arcto) return {};
        }

        // fitToPathAlign keeps the aligned start and unbent character
        // positions. Use just the visible advances, including internal spaces.
        auto first = std::lower_bound(_glyphs.begin(), _glyphs.end(), span_index, [this](auto const &g, unsigned i) {
            return _characters[g.in_character].in_span < i;
        });
        auto visible = _glyphs.end();
        std::vector<double> distances;
        double end = 0;
        bool gap = false;
        for (auto it = first; it != _glyphs.end(); ++it) {
            auto const &c = _characters[it->in_character];
            if (c.in_span != span_index) break;
            if (it->hidden || c.in_glyph < 0) {
                gap = !distances.empty();
                continue;
            }
            if (gap || !(it->advance > 0) || it->vertical_scale != 1 ||
                c.in_glyph != it - _glyphs.begin() || distances.size() > 4096) return {};
            auto const x = double(span.x_start) + c.x;
            if (distances.empty()) {
                visible = it;
                distances.push_back(loop ? x : std::max(0., x));
            }
            distances.push_back(x + it->advance / 2);
            end = x + it->advance;
        }
        if (distances.empty()) return {};
        distances.push_back(loop ? end : std::min(_path_fitted_length, end));
        if (!std::ranges::all_of(distances, [](double n) { return std::isfinite(n); }) ||
            !std::is_sorted(distances.begin(), distances.end())) return {};
        // Livarot sorts all cuts. A span shorter than a turn can cross the
        // seam once. Remember the size of the wrapped tail to restore glyph
        // order after cutting, including for negative aligned starts.
        std::size_t wrapped = 0;
        if (loop) {
            if (!(end - distances.front() < _path_fitted_length)) return {};
            for (auto &d : distances) {
                d = _wrapOnFittedPath(d);
                if (!(d >= 0 && d < _path_fitted_length)) return {};
            }
            wrapped = distances.end() - std::is_sorted_until(distances.begin(), distances.end());
        }
        int count = 0;
        std::unique_ptr<Path::cut_position[], decltype(&g_free)> cuts(
            const_cast<Path *>(_path_fitted)->CurvilignToPosition(distances.size(), distances.data(), count), g_free);
        if (!cuts || count != int(distances.size())) return {};
        auto const geometry = _path_fitted->MakePathVector();
        if (geometry.size() != 1 || geometry.front().size() != segments) return {};
        auto const &path = geometry.front();
        auto time = [](Path::cut_position const &cut) { return Geom::PathTime(cut.piece - 1, cut.t); };
        for (int i = 0; i < count; ++i) {
            auto const &cut = cuts[i];
            if (cut.piece < 1 || unsigned(cut.piece) > segments || !(cut.t >= 0 && cut.t <= 1) ||
                (i && time(cut) < time(cuts[i - 1]))) return {};
        }
        if (wrapped) std::rotate(cuts.get(), cuts.get() + wrapped, cuts.get() + count);
        for (int i = 1; i < count - 1; ++i) {
            // Each visible advance must agree with the same displacement.
            // Reject individual rotations and more complex positioning.
            auto const &g = *visible++;
            auto const axis = Geom::Point(std::cos(g.rotation), std::sin(g.rotation));
            auto const centre = g.transform(*this).translation() + axis * (g.advance / 2);
            auto const expected = path.pointAt(time(cuts[i])) + Geom::rot90(axis) * shift;
            if (!Geom::are_near(centre, expected, size * 1e-4)) return {};
        }
        auto from = time(cuts[0]), to = time(cuts[count - 1]);
        // A glyph straddling the join follows its chord. A shifted miter
        // would move farther than the glyph along that normal.
        auto const poly = !loop && !shift ? decoration_polyline(commands, span.font_size) : std::nullopt;
        if (wrapped ? !(to < from) : !(from < to)) return {};
        auto const em = span.font_size;
        auto const tolerance = em * std::min(underline, through) / 500;
        if (loop) {
            auto const whole = smooth_baseline(path, tolerance, true);
            auto const distance = std::max(lines.underline ? std::abs(data.underline_position) + underline / 2 : 0.,
                                           lines.line_through ? std::abs(data.line_through_position) + through / 2 : 0.);
            if (!whole || !convex_loop(*whole, em * distance + std::abs(shift))) return {};
        }
        auto base = poly ? std::optional(poly->portion(distances.front(), distances.back()))
                         : smooth_baseline(path.portion(from, to, wrapped != 0), tolerance, loop);
        if (!base) return {};
        auto const split = poly ? split_bend(*this, _characters, span_index, *poly) : std::nullopt;
        auto const draw = [&](Geom::PathVector &out, double offset, double width) {
            if (split) add_corner_line(out, split->base, offset, width, split->begin, split->end);
            if (!out.empty()) return;
            if (poly && base->size() > 1) {
                add_corner_line(out, *base, offset, width, 0, base->size());
            } else {
                add_curved_line(out, *base, offset, width, loop);
            }
        };
        Decoration result;
        if (lines.underline) draw(result.under, shift + data.underline_position * em, underline * em);
        if (lines.line_through) draw(result.over, shift - data.line_through_position * em, through * em);
        return result;
    }

    // The lines start at the leftmost letter of the span and run along with it.
    std::optional<Geom::Affine> rotation, start;
    double leftmost = 0.0, level = 0.0;
    std::optional<double> line_start;
    auto const line = _chunks[span.in_chunk].in_line;
    auto const first = std::lower_bound(_glyphs.begin(), _glyphs.end(), line, [this](auto const &glyph, unsigned index) {
        return _chunks[_spans[_characters[glyph.in_character].in_span].in_chunk].in_line < index;
    });
    for (auto glyph = first; glyph != _glyphs.end(); ++glyph) {
        auto const in_span = _characters[glyph->in_character].in_span;
        if (in_span > span_index) break;
        if (_characters[glyph->in_character].in_glyph == -1) continue;
        auto const matrix = glyph->transform(*this);
        if (!line_start) line_start = matrix.translation().x();
        if (in_span != span_index || glyph->glyph == 0x0fffffff) continue;
        if (!rotation) {
            if (matrix.isSingular()) return {};
            rotation = matrix.withoutTranslation().inverse();
        }
        auto const at = matrix.translation() * *rotation;
        if (!start) {
            level = at.y();
        } else if (std::abs(at.y() - level) > 1.0e-6) {
            // On a path, or with letters moved up or down. Lines that follow them are not made.
            return {};
        }
        if (!start || at.x() < leftmost) {
            leftmost = at.x();
            start = matrix;
        }
    }
    if (!start) return {};

    double const width = data.tspan_width / size;
    double const ascent = data.ascender / size;
    double const phase = std::max(0.0, (start->translation().x() - *line_start) / size);

    Decoration result;
    auto add = [&](Geom::PathVector &out, double y, double thickness) {
        add_decoration_line(out, style.text_decoration_style, extent, phase, width, y, thickness);
    };
    if (lines.underline) add(result.under, -data.underline_position, underline);
    if (lines.overline) add(result.under, ascent - data.underline_position + underline, underline);
    if (lines.line_through) add(result.over, data.line_through_position, through);
    if (lines.blink) {
        // It doesn't blink, but it shows which text has it.
        add(result.over, data.line_through_position - 2 * through, through);
        add(result.over, data.line_through_position + 2 * through, through);
    }
    result.under *= *start;
    result.over *= *start;
    return result;
}

std::shared_ptr<SPStyle const> Layout::decorationStyle(SPStyle const &style)
{
    // The lines take their paint from where the decoration was set: under red text with a blue
    // word in it, one red line.
    auto const *from = style.text_decoration.style_td ? style.text_decoration.style_td : &style;
    auto const &color = from->text_decoration_color;
    auto const &fill = from->text_decoration_fill;
    auto const &stroke = from->text_decoration_stroke;
    if (!color.set && !fill.set && !stroke.set) {
        return {std::shared_ptr<void>(), from};
    }
    // Or a paint of their own (NRStyleData).
    auto own = std::make_shared<SPStyle>(style.document);
    own->cascade(from);
    auto paint = [&](auto &to, SPIPaint const &set, SPIPaint const &text) {
        if (set.set) {
            *to.upcast() = set;
        } else if (color.set && (text.isColor() || text.isPaintserver())) {
            to.setColor(style.text_decoration_color.getColor());
        } else if (color.set) {
            to.setNone();
        }
    };
    paint(own->fill, fill, style.fill);
    paint(own->stroke, stroke, style.stroke);
    return own;
}

unsigned Layout::spanIndex(iterator const &character) const
{
    return _characters[character._char_index].in_span;
}

void Layout::show(DrawingGroup *parent, StyleAttachments &style_attachments, Geom::OptRect const &paintbox) const
{
    int glyph_index = 0;
    bool const group_opacity = simple_span_opacity(*this);
    std::vector<std::pair<SPObject const *, DrawingGroup *>> open;

    for (int i = 0; i < _spans.size(); i++) {
        if (_input_stream[_spans[i].in_input_stream_item]->Type() != TEXT_SOURCE) {
            continue;
        }

        if (_spans[i].line(this).hidden) {
            continue; // Line corresponds to text overflow. Don't show!
        }

        auto text_source = static_cast<InputStreamTextSource const *>(_input_stream[_spans[i].in_input_stream_item]);
        auto style = text_source->style;

        // For the metafile outputs, which draw lines of their own.
        _measureDecoration(i, style->text_decoration_data);

        auto drawing_text = new DrawingText(parent->drawing());

        // PROOF: an effect is applied to the text as a whole. SVG has none for a part of a text, and it
        // wasn't printed. Applied here as well, a shadow was drawn on a shadow.

        if (style->fill.isPaintserver()) {
            if (auto fill = style->getFillPaintServer()) {
                style_attachments.attachFill(drawing_text, fill, paintbox);
            }
        }

        if (style->stroke.isPaintserver()) {
            if (auto stroke = style->getStrokePaintServer()) {
                style_attachments.attachStroke(drawing_text, stroke, paintbox);
            }
        }

        while (glyph_index < _glyphs.size() && _characters[_glyphs[glyph_index].in_character].in_span == i) {
            if (_characters[_glyphs[glyph_index].in_character].in_glyph != -1) {
                Geom::Affine glyph_matrix = _glyphs[glyph_index].transform(*this);
                // Use maximum ascent and descent to ensure glyphs that extend outside the embox are fully drawn.
                drawing_text->addComponent(_spans[i].font,
                                           _glyphs[glyph_index].glyph,
                                           glyph_matrix,
                                           _glyphs[glyph_index].advance,
                                           _spans[i].line_height.getMaxAscent(),
                                           _spans[i].line_height.getMaxDescent());
            }
            glyph_index++;
        }
        auto lines = decoration(i);
        drawing_text->setDecoration(std::move(lines.under), std::move(lines.over));
        drawing_text->setItemBounds(paintbox);
        // Text spans must be painted in the right order (see inkscape/685)
        if (group_opacity && span_paints(*text_source)) {
            auto const groups = span_opacity_groups(*style);
            std::size_t common = 0;
            while (common < open.size() && common < groups.size() && open[common].first == groups[common]) ++common;
            open.resize(common);
            for (; common < groups.size(); ++common) {
                auto const owner = groups[common];
                auto group = new DrawingGroup(parent->drawing());
                (open.empty() ? parent : open.back().second)->appendChild(group);
                group->setStyle(nullptr); // Carry the parent's context-fill and context-stroke through the group.
                group->setItemBounds(paintbox);
                group->setOpacity(owner->style->opacity.as_double());
                open.emplace_back(owner, group);
            }
        }
        (open.empty() ? parent : open.back().second)->appendChild(drawing_text);
        // The style comes after that: a colour can be that of the marker's line or of the clone, which
        // the parent knows.
        drawing_text->setStyle(style);
        // Keep every advance and consume every glyph, including a hidden
        // middle span. Opacity does not remove the geometry of a clip.
        if (!span_visible(*text_source)) drawing_text->setVisible(false);
        else if (!span_paints(*text_source)) drawing_text->setOpacity(0);
        // Set item bounds without filter enlargement
        parent->setItemBounds(paintbox);
    }
}

Geom::OptRect Layout::bounds(Geom::Affine const &transform, bool with_stroke, int start, int length) const
{
    Geom::OptRect bbox;
    InputStreamItem const *previous = nullptr;
    bool paints = false;
    for (auto const &glyph : _glyphs) {
        if (glyph.hidden) continue; // To do: This and the next line should represent the same thing, use on or the other.
        if (_characters[glyph.in_character].in_glyph == -1) continue;
        if (start != -1 && (int) glyph.in_character < start) continue;
        if (length != -1) {
            if (start == -1)
                start = 0;
            if ((int) glyph.in_character > start + length) continue;
        }
        // Geometric bounds, including gradient coordinates, keep the whole
        // layout. Visual bounds only include spans that can leave a mark.
        if (with_stroke) {
            auto const *entry = _input_stream[glyph.span(this).in_input_stream_item];
            if (entry != previous) {
                previous = entry;
                paints = entry->Type() == TEXT_SOURCE && span_paints(*static_cast<InputStreamTextSource const *>(entry));
            }
            if (!paints) continue;
        }
        // this could be faster
        Geom::Affine glyph_matrix = glyph.transform(*this);
        Geom::Affine total_transform = glyph_matrix;
        total_transform *= transform;
        if(glyph.span(this).font) {
            Geom::OptRect glyph_rect = glyph.span(this).font->BBoxExact(glyph.glyph);
            if (glyph_rect) {
                auto glyph_box = *glyph_rect * total_transform;
                // FIXME: Expand rectangle by half stroke width, this doesn't include meters
                // and so is not the most ideal calculation, we could use the glyph Path here.
                if (with_stroke) {
                    Span const &span = _spans[_characters[glyph.in_character].in_span];
                    auto text_source = static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]);
                    if (!text_source->style->stroke.isNone()) {
                        double scale = transform.descrim() * Inkscape::stroke_scale(text_source->style->object);
                        glyph_box.expandBy(0.5 * text_source->style->stroke_width.computed * scale);
                    }
                }
                bbox.unionWith(glyph_box);
            }
        }
    }
    if (with_stroke && start == -1 && length == -1) {
        // PROOF: a line under the letters can reach past them.
        for (unsigned i = 0; i < _spans.size(); ++i) {
            auto const lines = decoration(i);
            for (auto const *path : {&lines.under, &lines.over}) {
                auto box = (*path * transform).boundsFast();
                if (!box) continue;
                auto const &style = *static_cast<InputStreamTextSource const *>(_input_stream[_spans[i].in_input_stream_item])->style;
                if (auto const own = decorationStyle(style); !own->stroke.isNone()) {
                    box->expandBy(0.5 * own->stroke_width.computed * transform.descrim() * Inkscape::stroke_scale(style.object));
                }
                bbox.unionWith(box);
            }
        }
    }
    return bbox;
}

/* This version is much simpler than the old one
*/
void Layout::print(SPPrintContext *ctx,
                   Geom::OptRect const &pbox, Geom::OptRect const &dbox, Geom::OptRect const &bbox,
                   Geom::Affine const &ctm) const
{
bool text_to_path         = ctx->module->textToPath();
#define MAX_DX 2048
float    hold_dx[MAX_DX]; // For smuggling dx values (character widths) into print functions, unlikely any simple text output will be longer than this.

Geom::Affine glyph_matrix;

    if (_input_stream.empty()) return;
    if (!_glyphs.size()) return; // yes, this can happen.
    if (text_to_path || _path_fitted) {
        for (auto const &glyph : _glyphs) {
            if (_characters[glyph.in_character].in_glyph == -1)continue; //invisible glyphs
            Span const &span = _spans[_characters[glyph.in_character].in_span];
            Geom::PathVector const *pv = span.font->PathVector(glyph.glyph);
            InputStreamTextSource const *text_source = static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]);
            if (pv && span_paints(*text_source)) {
                glyph_matrix = glyph.transform(*this);
                Geom::PathVector temp_pv = (*pv) * glyph_matrix;
                if (!text_source->style->fill.isNone())
                    ctx->fill(temp_pv, ctm, text_source->style, pbox, dbox, bbox);
                if (!text_source->style->stroke.isNone())
                    ctx->stroke(temp_pv, ctm, text_source->style, pbox, dbox, bbox);
            }
        }
    }
    else {
        /* index by characters, referencing glyphs and spans only as needed  */
        double char_x;
        int    doUTN  = CanUTN();  // Unicode to Nonunicode translation enabled if true
        Direction block_progression = _blockProgression();
        int oldtarget = 0;
        int ndx = 0;
        double rtl = 1.0;        // 1 L->R, -1 R->L, constant across a span. 1.0 for t->b b->t???

        for (unsigned char_index = 0 ; char_index < _characters.size() ; ) {
            Glib::ustring text_string;  // accumulate text for record in this
            Geom::Point g_pos(0,0);     // all strings are output at (0,0) because we do the translation using the matrix
            int glyph_index = _characters[char_index].in_glyph;
            if(glyph_index == -1){  // if the character maps to an invisible glyph we cannot know its geometry, so skip it and move on
                char_index++;
                continue;
            }
            float ky = _glyphs[glyph_index].y;  // For smuggling y kern value for span // same value for all positions in a span
            unsigned span_index  = _characters[char_index].in_span;
            Span const &span = _spans[span_index];
            char_x = 0.0;
            Glib::ustring::const_iterator text_iter = span.input_stream_first_character;
            InputStreamTextSource const *text_source = static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]);
            if (!span_paints(*text_source)) {
                do { ++char_index; } while (char_index < _characters.size() && _characters[char_index].in_span == span_index);
                continue;
            }
            glyph_matrix = Geom::Scale(1.0, -1.0) * (Geom::Affine)Geom::Rotate(_glyphs[glyph_index].rotation);
            if (block_progression == LEFT_TO_RIGHT || block_progression == RIGHT_TO_LEFT) {
                glyph_matrix[4] = span.line(this).baseline_y + span.baseline_shift;
                // since we're outputting character codes, not glyphs, we want the character x
                glyph_matrix[5] = span.chunk(this).left_x + span.x_start + _characters[_glyphs[glyph_index].in_character].x;
            } else {
                glyph_matrix[4] = span.chunk(this).left_x + span.x_start + _characters[_glyphs[glyph_index].in_character].x;
                glyph_matrix[5] = span.line(this).baseline_y + span.baseline_shift;
            }
            switch(span.direction){
                case Layout::TOP_TO_BOTTOM:
                case Layout::BOTTOM_TO_TOP:
                case Layout::LEFT_TO_RIGHT: rtl =  1.0; break;
                case Layout::RIGHT_TO_LEFT: rtl = -1.0; break;
            }
            if(doUTN){
                oldtarget=SingleUnicodeToNon(*text_iter); // this should only ever be with a 1:1 glyph:character situation
            }

            // accumulate a record to write

            unsigned lc_index  = char_index;
            unsigned hold_iisi = _spans[span_index].in_input_stream_item;
            int newtarget = 0;
            while(true){
                glyph_index = _characters[lc_index].in_glyph;
                if(glyph_index == -1){  // end of a line within a paragraph, for instance
                    lc_index++;
                    break;
                }

                // always append if here
                text_string += *text_iter;

                // figure out char widths, used by EMF, not currently used elsewhere
                double cwidth;
                if(lc_index == _glyphs[glyph_index].in_character){  // Glyph width is used only for the first character, these may be 0
                    cwidth = rtl * _glyphs[glyph_index].advance; // advance might be zero
                }
                else {
                    cwidth = 0;
                }
                char_x += cwidth;
/*
std:: cout << "DEBUG Layout::print in while "
<< " char_index "  << char_index
<< " lc_index "    << lc_index
<< " character "   << std::hex << (int) *text_iter << std::dec
<< " glyph_index " << glyph_index
<< " glyph_xy " << _glyphs[glyph_index].x << " , " << _glyphs[glyph_index].y
<< " span_index "  << span_index
<< " hold_iisi  "  << hold_iisi
<< std::endl; //DEBUG
*/
                if(ndx < MAX_DX){
                    hold_dx[ndx++] = fabs(cwidth);
                }
                else { // silently truncate any text line silly enough to be longer than MAX_DX
                    lc_index = _characters.size();
                    break;
                }


                // conditions that prevent this character from joining the record
                lc_index++;
                if(lc_index >= _characters.size()) break; // nothing more to process, so it must be the end of the record
                ++text_iter;
                if(doUTN)newtarget=SingleUnicodeToNon(*text_iter); // this should only ever be with a 1:1 glyph:character situation
                if(newtarget != oldtarget)break;     // change in unicode to nonunicode translation status
                // MUST exit on any major span change, but not on some little events, like a font substitution event irrelevant for the file save
                unsigned next_span_index = _characters[lc_index].in_span;
                if(span_index != next_span_index){
                    /* on major changes break out of loop.
                       1st case usually indicates an entire input line has been processed (out of several in a paragraph)
                       2nd case usually indicates that a format change within a line (font/size/color/etc) is present.
                    */
/*
std:: cout << "DEBUG Layout::print in while  ---  "
<< " char_index "  << char_index
<< " lc_index "    << lc_index
<< " cwidth " << cwidth
<< " _char.x (next) " << (lc_index < _characters.size() ? _characters[lc_index].x : -1)
<< " char_x (end this)" << char_x
<< " diff " << fabs(char_x - _characters[lc_index].x)
<< " oldy " << ky
<< " nexty " << _glyphs[_characters[lc_index].in_glyph].y
<< std::endl; //DEBUG
*/
                    if(hold_iisi != _spans[next_span_index].in_input_stream_item)break; // major change, font, size, color, etc, must exit
                    if(fabs(char_x - _spans[next_span_index].x_start) >= 1e-4)break;    // xkerning change
                    if(ky != _glyphs[_characters[lc_index].in_glyph].y)break;           // ykerning change
                    /*
                       None of the above?  Then this is a minor "pangito", update span_index and keep going.
                       The font used by the display may have failed over, but print does not care and can continue to use
                       whatever was specified in the XML.
                    */
                    span_index  = next_span_index;
                    text_iter   = _spans[span_index].input_stream_first_character;
                }

            }
            // write it
            ctx->bind(glyph_matrix, 1.0);

            // the dx array is smuggled through to the EMF driver (ignored by others) as:
            //    text<nul>w1 w2 w3 ...wn<nul><nul>
            // where the widths are floats 7 characters wide, including the space

            char *smuggle_string=smuggle_adxkyrtl_in(text_string.c_str(),ndx, &hold_dx[0], ky, rtl);
            ctx->text(smuggle_string, g_pos, text_source->style);
            free(smuggle_string);
            ctx->release();
            ndx = 0;
            char_index = lc_index;
        }
    }
}


void Layout::showGlyphs(CairoRenderContext *ctx, Geom::OptRect const &box) const
{
    if (_input_stream.empty()) return;

    bool const group_opacity = simple_span_opacity(*this);
    std::vector<SPObject const *> open;
    auto set_groups = [&](std::vector<SPObject const *> const &groups) {
        std::size_t common = 0;
        while (common < open.size() && common < groups.size() && open[common] == groups[common]) ++common;
        while (open.size() > common) {
            ctx->popLayer();
            ctx->popState();
            open.pop_back();
        }
        for (; common < groups.size(); ++common) {
            auto owner = groups[common];
            ctx->pushState();
            ctx->setStateForStyle(owner->style);
            ctx->setStateMergeOpacity(false);
            ctx->pushLayer();
            open.push_back(owner);
        }
    };

    // The letters can come in several pieces and passes. The lines under them all come
    // first, and those through them last.
    auto show_lines = [&](bool under) {
        for (unsigned i = 0; i < _spans.size(); ++i) {
            auto const lines = decoration(i);
            auto const &path = under ? lines.under : lines.over;
            if (path.empty()) continue;
            auto const *style = static_cast<InputStreamTextSource const *>(_input_stream[_spans[i].in_input_stream_item])->style;
            ctx->renderTextDecoration(path, *decorationStyle(*style), box);
        }
    };
    if (!group_opacity) show_lines(true);

    // The second pass is used to draw fill over stroke in a way that doesn't
    // cause some glyph chunks to be painted over others.
    bool second_pass = false;

    for (unsigned pass = 0; pass <= second_pass; pass++) {
        for (unsigned glyph_index = 0 ; glyph_index < _glyphs.size() ; ) {
            if (_characters[_glyphs[glyph_index].in_character].in_glyph == -1) {
                // invisible glyphs
                unsigned same_character = _glyphs[glyph_index].in_character;
                while (glyph_index < _glyphs.size() && _glyphs[glyph_index].in_character == same_character) {
                    glyph_index++;
                }
                continue;
            }
            Span const &span = _spans[_characters[_glyphs[glyph_index].in_character].in_span];
            InputStreamTextSource const *text_source = static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]);

            // PROOF: the letters of a span are painted together, as on the canvas. One by one, strokes that
            // are see-through showed where two letters touch. Letters turned one by one are runs of their own.
            std::vector<CairoGlyphRun> runs;
            unsigned const this_span = _characters[_glyphs[glyph_index].in_character].in_span;
            bool const paints = span_paints(*text_source);
            for (; glyph_index < _glyphs.size(); ++glyph_index) {
                auto const &character = _characters[_glyphs[glyph_index].in_character];
                if (character.in_span != this_span) break;
                if (!paints || character.in_glyph == -1) continue;
                auto const place = _glyphs[glyph_index].transform(*this);
                auto const font_matrix = Geom::Scale(1, -1) * place.withoutTranslation();
                if (runs.empty() || runs.back().font_matrix != font_matrix) runs.push_back({font_matrix, {}});
                runs.back().glyphs.push_back({_glyphs[glyph_index].glyph, place[4], place[5]});
            }

            if (runs.empty() || span.line(this).hidden) continue;
            auto const *style = text_source->style;
            if (group_opacity) {
                // Close the pen, fill and both decorations together before
                // changing groups. A second pass over the story would
                // apply opacity twice where the pen touches its fill.
                set_groups(span_opacity_groups(*style));
                auto const lines = decoration(this_span);
                if (!lines.under.empty()) ctx->renderTextDecoration(lines.under, *decorationStyle(*style), box);
                if (ctx->renderGlyphtext(span.font->get_font(), runs, style, false, box)) {
                    ctx->renderGlyphtext(span.font->get_font(), runs, style, true, box);
                }
                if (!lines.over.empty()) ctx->renderTextDecoration(lines.over, *decorationStyle(*style), box);
            } else {
                second_pass |= ctx->renderGlyphtext(span.font->get_font(), runs, style, pass, box);
            }
        }
    }
    if (group_opacity) set_groups({});
    else show_lines(false);
}

#if DEBUG_TEXTLAYOUT_DUMPASTEXT
// these functions are for dumpAsText() only. No need to translate
static char const *direction_to_text(Layout::Direction d)
{
    switch (d) {
        case Layout::LEFT_TO_RIGHT: return "ltr";
        case Layout::RIGHT_TO_LEFT: return "rtl";
        case Layout::TOP_TO_BOTTOM: return "ttb";
        case Layout::BOTTOM_TO_TOP: return "btt";
    }
    return "???";
}

static char const *style_to_text(PangoStyle s)
{
    switch (s) {
        case PANGO_STYLE_NORMAL: return "upright";
        case PANGO_STYLE_ITALIC: return "italic";
        case PANGO_STYLE_OBLIQUE: return "oblique";
    }
    return "???";
}

static std::string weight_to_text(PangoWeight w)
{
    switch (w) {
        case PANGO_WEIGHT_THIN      : return "thin";
        case PANGO_WEIGHT_ULTRALIGHT: return "ultralight";
        case PANGO_WEIGHT_LIGHT     : return "light";
        case PANGO_WEIGHT_SEMILIGHT : return "semilight";
        case PANGO_WEIGHT_BOOK      : return "book";
        case PANGO_WEIGHT_NORMAL    : return "normalweight";
        case PANGO_WEIGHT_MEDIUM    : return "medium";
        case PANGO_WEIGHT_SEMIBOLD  : return "semibold";
        case PANGO_WEIGHT_BOLD      : return "bold";
        case PANGO_WEIGHT_ULTRABOLD : return "ultrabold";
        case PANGO_WEIGHT_HEAVY     : return "heavy";
        case PANGO_WEIGHT_ULTRAHEAVY: return "ultraheavy";
    }
    return std::to_string(w);
}
#endif //DEBUG_TEXTLAYOUT_DUMPASTEXT

Glib::ustring Layout::getFontFamily(unsigned span_index) const
{
    if (span_index >= _spans.size())
        return "";

    if (_spans[span_index].font) {
        return sp_font_description_get_family(_spans[span_index].font->get_descr());
    }

    return "";
}

#if DEBUG_TEXTLAYOUT_DUMPASTEXT
Glib::ustring Layout::dumpAsText() const
{
    Glib::ustring result;
    Glib::ustring::const_iterator icc;
    char line[256];

    result = Glib::ustring::compose("spans     %1\nchars     %2\nglyphs    %3\n", _spans.size(), _characters.size(), _glyphs.size());
    if(_characters.size() > 1){
        unsigned lastspan=5000;
        for(unsigned j = 0; j < _characters.size() ; j++){
            if(lastspan != _characters[j].in_span){
                lastspan = _characters[j].in_span;
                icc = _spans[lastspan].input_stream_first_character;
            }
            snprintf(line, sizeof(line), "char     %4u: '%c' 0x%4.4x x=%8.4f glyph=%3d span=%3d\n", j, *icc, *icc, _characters[j].x,  _characters[j].in_glyph,  _characters[j].in_span);
            result += line;
            ++icc;
        }
    }
    if(_glyphs.size()){
        for(unsigned j = 0; j < _glyphs.size() ; j++){
            snprintf(line, sizeof(line), "glyph    %4u: %4d (%8.4f,%8.4f) rot=%8.4f cx=%8.4f char=%4d\n",
                j, _glyphs[j].glyph, _glyphs[j].x, _glyphs[j].y, _glyphs[j].rotation, _glyphs[j].width, _glyphs[j].in_character);
            result += line;
        }
    }

    for (unsigned span_index = 0 ; span_index < _spans.size() ; span_index++) {
        result += Glib::ustring::compose("==== span %1 \n", span_index)
               +  Glib::ustring::compose("  in para %1 (direction=%2)\n", _lines[_chunks[_spans[span_index].in_chunk].in_line].in_paragraph,
                 direction_to_text(_paragraphs[_lines[_chunks[_spans[span_index].in_chunk].in_line].in_paragraph].base_direction))
               +  Glib::ustring::compose("  in source %1 (type=%2, cookie=%3)\n", _spans[span_index].in_input_stream_item,
                 _input_stream[_spans[span_index].in_input_stream_item]->Type(),
                 _input_stream[_spans[span_index].in_input_stream_item]->source)
               +  Glib::ustring::compose("  in line %1 (baseline=%2, shape=%3)\n", _chunks[_spans[span_index].in_chunk].in_line,
                 _lines[_chunks[_spans[span_index].in_chunk].in_line].baseline_y,
                 _lines[_chunks[_spans[span_index].in_chunk].in_line].in_shape)
               +  Glib::ustring::compose("  in chunk %1 (x=%2, baselineshift=%3)\n", _spans[span_index].in_chunk, _chunks[_spans[span_index].in_chunk].left_x, _spans[span_index].baseline_shift);

        if (_spans[span_index].font) {
            const char* variations = pango_font_description_get_variations(_spans[span_index].font->descr);
            result += Glib::ustring::compose(
                "    font '%1' %2 %3 %4 %5\n",
                sp_font_description_get_family(_spans[span_index].font->descr),
                _spans[span_index].font_size,
                style_to_text( pango_font_description_get_style(_spans[span_index].font->descr) ),
                weight_to_text( pango_font_description_get_weight(_spans[span_index].font->descr) ),
                (variations?variations:"")
            );
        }
        result += Glib::ustring::compose("    x_start = %1, x_end = %2\n", _spans[span_index].x_start, _spans[span_index].x_end)
               +  Glib::ustring::compose("    line height: ascent %1, descent %2\n", _spans[span_index].line_height.ascent, _spans[span_index].line_height.descent)
               +  Glib::ustring::compose("    direction %1, block-progression %2\n", direction_to_text(_spans[span_index].direction), direction_to_text(_spans[span_index].block_progression))
               +  "    ** characters:\n";
        Glib::ustring::const_iterator iter_char = _spans[span_index].input_stream_first_character;
        // very inefficient code. what the hell, it's only debug stuff.
        for (unsigned char_index = 0 ; char_index < _characters.size() ; char_index++) {
            union {const PangoLogAttr* pattr; const unsigned* uattr;} u;
            u.pattr = &_characters[char_index].char_attributes;
            if (_characters[char_index].in_span != span_index) continue;
            if (_input_stream[_spans[span_index].in_input_stream_item]->Type() != TEXT_SOURCE) {
                snprintf(line, sizeof(line), "      %u: control x=%f flags=%03x glyph=%d\n", char_index, _characters[char_index].x, *u.uattr, _characters[char_index].in_glyph);
            } else {  // some text has empty tspans, iter_char cannot be dereferenced
                snprintf(line, sizeof(line), "      %u: '%c' 0x%4.4x x=%f flags=%03x glyph=%d\n", char_index, *iter_char, *iter_char, _characters[char_index].x, *u.uattr, _characters[char_index].in_glyph);
                ++iter_char;
            }
            result += line;
        }
        result += "    ** glyphs:\n";
        for (unsigned glyph_index = 0 ; glyph_index < _glyphs.size() ; glyph_index++) {
            if (_characters[_glyphs[glyph_index].in_character].in_span != span_index) continue;
            snprintf(line, sizeof(line), "      %u: %d (%f,%f) rot=%f cx=%f char=%d\n", glyph_index, _glyphs[glyph_index].glyph, _glyphs[glyph_index].x, _glyphs[glyph_index].y, _glyphs[glyph_index].rotation, _glyphs[glyph_index].width, _glyphs[glyph_index].in_character);
            result += line;
        }
        result += "\n";
    }
    result += "EOT\n";
    return result;
}
#endif //DEBUG_TEXTLAYOUT_DUMPASTEXT

void Layout::fitToPathAlign(SVGLength const &startOffset, Path const &path,
                            std::optional<std::pair<double, double>> const &active,
                            bool automatic_spacing, double points_per_unit)
{
    auto const pathv = path.MakePathVector();
    if (pathv.empty()) return;
    bool const closed = pathv[0].closed();
    double const path_length = const_cast<Path &>(path).Length();
    _path_fitted_closed = closed;
    _path_fitted_length = path_length;
    _path_auto_requested = automatic_spacing;
    if (automatic_spacing) _buildPathSpacing(path, points_per_unit);
    double const period = _path_spacing.empty() ? path_length : _path_spacing.back().second;
    double offset = 0.0;

    if (startOffset._set) {
        if (startOffset.unit == SVGLength::PERCENT)
            offset = startOffset.computed * const_cast<Path&>(path).Length();
        else
            offset = startOffset.computed;
    }
    offset = _pathMetric(offset);

    double fitted_width = _getChunkWidth(0);
    double prefix_limit = std::numeric_limits<double>::infinity();
    if (active && !_characters.empty()) {
        double const last = std::min(active->second, closed ? active->first + path_length : path_length);
        double const available = std::max(0.0, _pathMetric(last) - _pathMetric(active->first));
        if (fitted_width > available) {
            // Illustrator aligns the prefix that fits, not the full overflowing story.
            // Keep the story untouched, and let the normal visibility test hide its tail.
            fitted_width = 0;
            double last_break = 0, break_width = 0, ink_width = 0;
            for (unsigned i = 0; i < _characters.size();) {
                double const begin = _characters[i].span(this).x_start + _characters[i].x;
                if (i && _characters[i].char_attributes.is_line_break) {
                    last_break = begin;
                    break_width = ink_width;
                }
                unsigned next = i + 1;
                while (next < _characters.size() &&
                       (_characters[next].in_glyph == -1 || !_characters[next].char_attributes.is_cursor_position)) ++next;
                auto const first_glyph = _characters[i].in_glyph;
                auto const last_glyph = next == _characters.size() ? _glyphs.size() : std::size_t(_characters[next].in_glyph);
                double width = 0;
                if (first_glyph >= 0) for (auto k = std::size_t(first_glyph); k < last_glyph; ++k) width += _glyphs[k].advance;
                double const end = _characters[i].span(this).x_start + _characters[i].x + width;
                if (end > available + 1e-6) {
                    // Path type breaks at a word boundary when one exists. An unbroken
                    // word still clips by cluster. Trailing spaces do not shift alignment.
                    prefix_limit = last_break > 0 ? last_break : begin;
                    if (last_break > 0) fitted_width = break_width;
                    break;
                }
                fitted_width = std::max(fitted_width, end);
                if (!g_unichar_isspace(_characters[i].the_char)) ink_width = fitted_width;
                i = next;
            }
        }
    }
    Alignment alignment = _paragraphs.empty() ? LEFT : _paragraphs.front().alignment;
    switch (alignment) {
        case CENTER:
            offset -= fitted_width * 0.5;
            break;
        case RIGHT:
            offset -= fitted_width;
            break;
        default:
            break;
    }

    if (_characters.empty()) {
        int unused = 0;
        double position = _pathDistance(offset);
        Path::cut_position *point_otp = const_cast<Path&>(path).CurvilignToPosition(1, &position, unused);
        if (position >= 0.0 && point_otp != nullptr && point_otp[0].piece >= 0) {
            Geom::Point point;
            Geom::Point tangent;
            const_cast<Path&>(path).PointAndTangentAt(point_otp[0].piece, point_otp[0].t, point, tangent);
            _empty_cursor_shape.position = point;
            if (_directions_are_orthogonal(_blockProgression(), TOP_TO_BOTTOM)) {
                _empty_cursor_shape.rotation = atan2(-tangent[Geom::X], tangent[Geom::Y]);
            } else {
                _empty_cursor_shape.rotation = atan2(tangent[Geom::Y], tangent[Geom::X]);
            }
        }
        g_free(point_otp);
    }

    // A hidden cluster must not be undone by a later visible one on a closed path.
    bool truncated = false;
    for (unsigned char_index = 0 ; char_index < _characters.size() ; ) {
        Span const &span = _characters[char_index].span(this);

        size_t next_cluster_char_index = 0; // TODO refactor to not bump via for loops
        for (next_cluster_char_index = char_index + 1 ; next_cluster_char_index < _characters.size() ; next_cluster_char_index++) {
            if (_characters[next_cluster_char_index].in_glyph != -1 && _characters[next_cluster_char_index].char_attributes.is_cursor_position)
            {
                break;
            }
        }

        size_t next_cluster_glyph_index = 0;
        if (next_cluster_char_index == _characters.size()) {
            next_cluster_glyph_index = _glyphs.size();
        } else {
            next_cluster_glyph_index = _characters[next_cluster_char_index].in_glyph;
        }

        double start_offset = offset + span.x_start + _characters[char_index].x;
        if (closed) start_offset += period;

        double cluster_width = 0.0;
        size_t const current_cluster_glyph_index = _characters[char_index].in_glyph;
        for (size_t glyph_index = current_cluster_glyph_index ; glyph_index < next_cluster_glyph_index ; glyph_index++)
        {
            cluster_width += _glyphs[glyph_index].advance;
        }
        // TODO block progression?
        if (span.direction == RIGHT_TO_LEFT)
        {
            start_offset -= cluster_width;
        }
        double end_offset = start_offset + cluster_width;

        int unused = 0;
        double const unwrapped_midpoint = _pathDistance((start_offset + end_offset) * 0.5 -
                                                       (closed ? period : 0));
        double midpoint_offset = _pathDistance((start_offset + end_offset) * 0.5);
        start_offset = _pathDistance(start_offset);
        end_offset = _pathDistance(end_offset);

        if (closed && path_length > Geom::EPSILON) {
            midpoint_offset = std::fmod(midpoint_offset, path_length);
        }

        // as far as I know these functions are const, they're just not marked as such
        Path::cut_position *midpoint_otp = const_cast<Path&>(path).CurvilignToPosition(1, &midpoint_offset, unused);
        // Round a closed path the active portion can run on past the path's start (PROOF,
        // 2026-10-23: Illustrator's brackets), but never a second time round.
        double const unwrapped_end = end_offset - (closed ? path_length : 0);
        // The path's editable polyline is flattened at 0.01 units; brackets use exact
        // cubic lengths. Do not hide the final right-aligned glyph for that tiny error.
        double const end_tolerance = active ? std::min(0.01, double(span.font_size) * 0.001) : 0;
        bool const within_active = active ? (unwrapped_midpoint >= active->first &&
                                              unwrapped_end <=
                                                  std::min(active->second, closed ? active->first + path_length : path_length) + end_tolerance) :
                                   !automatic_spacing || !closed ||
                                   (unwrapped_midpoint >= _pathDistance(offset) && unwrapped_midpoint <= _pathDistance(offset + period));
        bool const in_prefix = span.x_start + _characters[char_index].x < prefix_limit;
        if (within_active && in_prefix && !((automatic_spacing || active) && truncated) && midpoint_offset >= 0.0 && midpoint_otp != nullptr && midpoint_otp[0].piece >= 0) {
            Geom::Point midpoint;
            Geom::Point tangent;
            const_cast<Path&>(path).PointAndTangentAt(midpoint_otp[0].piece, midpoint_otp[0].t, midpoint, tangent);

            if (start_offset >= 0.0 && end_offset >= 0.0) {
                Path::cut_position *start_otp = const_cast<Path&>(path).CurvilignToPosition(1, &start_offset, unused);
                if (start_otp != nullptr && start_otp[0].piece >= 0) {
                    Path::cut_position *end_otp = const_cast<Path&>(path).CurvilignToPosition(1, &end_offset, unused);
                    if (end_otp != nullptr && end_otp[0].piece >= 0) {
                        bool on_same_subpath = true;
                        for (const auto & pt : path.pts) {
                            if (pt.piece <= start_otp[0].piece) continue;
                            if (pt.piece >= end_otp[0].piece) break;
                            if (pt.isMoveTo == polyline_moveto) {
                                on_same_subpath = false;
                                break;
                            }
                        }
                        if (on_same_subpath) {
                            // both points were on the same subpath (without this test the angle is very weird)
                            Geom::Point startpoint, endpoint;
                            const_cast<Path&>(path).PointAt(start_otp[0].piece, start_otp[0].t, startpoint);
                            const_cast<Path&>(path).PointAt(end_otp[0].piece, end_otp[0].t, endpoint);
                            if (endpoint != startpoint) {
                                tangent = endpoint - startpoint;
                                tangent.normalize();
                            }
                        }
                        g_free(end_otp);
                    }
                    g_free(start_otp);
                }
            }

            if (_directions_are_orthogonal(_blockProgression(), TOP_TO_BOTTOM)) {
                double rotation = atan2(-tangent[Geom::X], tangent[Geom::Y]);
                for (size_t glyph_index = current_cluster_glyph_index; glyph_index < next_cluster_glyph_index ; glyph_index++) {
                    _glyphs[glyph_index].x = midpoint[Geom::Y] - tangent[Geom::X] * _glyphs[glyph_index].y - span.chunk(this).left_x;
                    _glyphs[glyph_index].y = midpoint[Geom::X] + tangent[Geom::Y] * _glyphs[glyph_index].y - _lines.front().baseline_y;
                   _glyphs[glyph_index].rotation += rotation;
                }
            } else {
                double rotation = atan2(tangent[Geom::Y], tangent[Geom::X]);
                for (size_t glyph_index = current_cluster_glyph_index; glyph_index < next_cluster_glyph_index ; glyph_index++) {
                    double tangent_shift = -cluster_width * 0.5 + _glyphs[glyph_index].x - (_characters[char_index].x + span.x_start);
                    if (span.direction == RIGHT_TO_LEFT)
                    {
                        tangent_shift += cluster_width;
                    }
                    _glyphs[glyph_index].x = midpoint[Geom::X] + tangent[Geom::X] * tangent_shift - tangent[Geom::Y] * _glyphs[glyph_index].y - span.chunk(this).left_x;
                    _glyphs[glyph_index].y = midpoint[Geom::Y] + tangent[Geom::Y] * tangent_shift + tangent[Geom::X] * _glyphs[glyph_index].y - _lines.front().baseline_y;
                    _glyphs[glyph_index].rotation += rotation;
                }
            }
        } else {  // outside the bounds of the path: hide the glyphs
            // PDF output consumes the glyph visibility flag, whereas canvas and
            // editing use the character's glyph reference. Keep both in sync.
            for (size_t glyph_index = current_cluster_glyph_index; glyph_index < next_cluster_glyph_index; ++glyph_index) {
                _glyphs[glyph_index].hidden = true;
            }
            _characters[char_index].in_glyph = -1;
            truncated = true;
        }
        g_free(midpoint_otp);

        char_index = next_cluster_char_index;
    }

    for (auto & _span : _spans) {
        _span.x_start += offset;
        _span.x_end += offset;
    }

    _input_truncated = truncated;
    _path_fitted = &path;
    _path_fitted_closed = closed;
    _path_fitted_length = path_length;
}

Geom::PathVector Layout::convertToCurves() const
{
    return convertToCurves(begin(), end());
}

Geom::PathVector Layout::convertToCurves(iterator const &from_glyph, iterator const &to_glyph) const
{
    Geom::PathVector curve;

    for (int glyph_index = std::max(0, from_glyph._glyph_index) ; glyph_index < to_glyph._glyph_index ; glyph_index++) {
        if (_characters[_glyphs[glyph_index].in_character].in_glyph == -1) continue;
        Span const &span = _glyphs[glyph_index].span(this);
        if (!span_visible(*static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]))) continue;
        Geom::Affine glyph_matrix = _glyphs[glyph_index].transform(*this);
        Geom::PathVector const *pathv = span.font->PathVector(_glyphs[glyph_index].glyph);
        if (pathv) {
            Geom::PathVector pathv_trans = *pathv * glyph_matrix;
            pathvector_append(curve, std::move(pathv_trans));
        }
    }

    return curve;
}

Geom::PathVector Layout::convertToSVG(iterator const &from_glyph, iterator const &to_glyph,
                                      std::vector<std::pair<std::string, Geom::Affine>> &svgOut) const
{
    Geom::PathVector curve;

    for (int glyph_index = std::max(0, from_glyph._glyph_index); glyph_index < to_glyph._glyph_index; glyph_index++) {
        if (_characters[_glyphs[glyph_index].in_character].in_glyph == -1) continue;
        Span const &span = _glyphs[glyph_index].span(this);
        if (!span_outlines(*static_cast<InputStreamTextSource const *>(_input_stream[span.in_input_stream_item]))) continue;
        Geom::Affine glyph_matrix = _glyphs[glyph_index].transform(*this);
        auto glyph_id = _glyphs[glyph_index].glyph;
        auto &font = span.font;
        auto glyph = font->LoadGlyph(glyph_id);
        if (!glyph) {
            continue;
        }
        if (font->FontHasSVG()) {
            auto svg = font->GlyphSvg(glyph_id);
            if (!svg.empty()) {
                auto scale = 1.0 / font->GetDesignUnits();
                svgOut.emplace_back(std::move(svg), Geom::Scale(scale, -scale) * glyph_matrix);
            }
            continue;
        }
        Geom::PathVector const *pathv = span.font->PathVector(glyph_id);
        if (pathv) {
            Geom::PathVector pathv_trans = *pathv * glyph_matrix;
            pathvector_append(curve, std::move(pathv_trans));
        }
    }

    return curve;
}

void Layout::transform(Geom::Affine const &transform)
{
    // this is all massively oversimplified
    // I can't actually think of anybody who'll want to use it at the moment, so it'll stay simple
    for (auto & _glyph : _glyphs) {
        Geom::Point point(_glyph.x, _glyph.y);
        point *= transform;
        _glyph.x = point[0];
        _glyph.y = point[1];
    }
}

double Layout::getTextLengthIncrementDue() const
{
    if (textLength._set && textLengthIncrement != 0 && lengthAdjust == Inkscape::Text::Layout::LENGTHADJUST_SPACING) {
        return textLengthIncrement;
    }
    return 0;
}


double Layout::getTextLengthMultiplierDue() const
{
    if (textLength._set && textLengthMultiplier != 1 && (lengthAdjust == Inkscape::Text::Layout::LENGTHADJUST_SPACINGANDGLYPHS)) {
        return textLengthMultiplier;
    }
    return 1;
}

double Layout::getActualLength() const
{
    double length = 0;
    for (std::vector<Span>::const_iterator it_span = _spans.begin() ; it_span != _spans.end() ; it_span++) {
        // take x_end of the last span of each chunk
        if (it_span == _spans.end() - 1 || (it_span + 1)->in_chunk != it_span->in_chunk)
            length += it_span->x_end;
    }
    return length;


}

}//namespace Text
}//namespace Inkscape

std::ostream &operator<<(std::ostream &out, const Inkscape::Text::Layout::FontMetrics &f) {
    out << " emSize: "  << f.emSize()
        << " ascent: "  << f.ascent
        << " descent: " << f.descent
        << " xheight: " << f.xheight;
    return out;
}

std::ostream &operator<<(std::ostream &out, const Inkscape::Text::Layout::FontMetrics *f) {
    out << " emSize: "  << f->emSize()
        << " ascent: "  << f->ascent
        << " descent: " << f->descent
        << " xheight: " << f->xheight;
    return out;
}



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
