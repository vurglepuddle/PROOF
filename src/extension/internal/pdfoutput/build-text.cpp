// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Specific functionality for text handling
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "build-text.h"
#include "build-dashes.h"

#include "build-drawing.h"
#include "export-outlines.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "libnrtype/Layout-TNG.h"
#include "libnrtype/text-paint.h"
#include "libnrtype/font-instance.h"
#include "style.h"
#include "object/sp-gradient.h"
#include "object/sp-string.h"
#include "object/even-stroke.h"
#include "object/sp-item.h"
#include "style-text.h"
#include "text-editing.h"
#include "util-string/string-convert.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

static std::string unicodeToUtf8(std::vector<gunichar> const &chars)
{
    std::string text;
    for (auto c : chars) {
        text += unicode_char_to_utf8(c);
    }
    return text;
}

TextContext::TextContext(Document &doc, capypdf::DrawContext &ctx, bool soft_mask, SPItem const *item,
                         PaintFrame const &frame)
    : _doc(doc)
    , _ctx(ctx)
    , _tx(ctx.text_new())
    , _soft_mask(soft_mask)
    , _frame(frame)
    // What the text was entered with (DrawContext::paint_item_impl).
    , _dashed(item && !item->style->stroke_dasharray.get_computed().empty())
{}

/**
 * PROOF: A fading gradient has a mask of its own, and so an operation of its own. So has what viewers get
 * wrong in one text object: a stretched pen, a gradient or pattern stroked (black in Poppler), a pattern
 * that is half see-through.
 *
 * What is see-through is painted once in all of a text object (PDF's text knockout): there a stroke would
 * wipe out the fill under it, and a run the one before it. On the canvas they show through each other.
 */
bool splits_text(SPItem const &item)
{
    if (shows_even_stroke(item)) return true;
    auto const *layout = te_get_layout(&item);
    return layout && std::ranges::any_of(layout->input_stream(), [layout](auto const *entry) {
        auto const *source = dynamic_cast<Text::Layout::InputStreamTextSource const *>(entry);
        if (!source || !Text::span_paints(*source)) return false;
        auto const &style = *source->style;
        auto see_through = [](SPIPaint const &paint, double opacity) {
            return !paint.isNone() && (opacity < 1.0 || (paint.isColor() && paint.getColor().getOpacity() < 1.0));
        };
        if (style.stroke.isPaintserver() || see_through(style.stroke, style.stroke_opacity.as_double())) return true;
        if (see_through(style.fill, style.fill_opacity.as_double()) &&
            (!style.stroke.isNone() || layout->spans().size() > 1)) return true;
        if (!style.fill.isPaintserver()) return false;
        auto const *paint = style.fill.href->getObject();
        return is<SPGradient>(paint) ? gradient_has_transparency(paint) : style.fill_opacity.as_double() < 1.0;
    });
}

// Both clipping and painting position the glyphs from the layout in render_text.
// Tm carries the size and TJ already includes the letter spacing. Setting Tc as
// well would add a second, font-size-dependent gap after each glyph.
bool TextContext::try_set_font(std::shared_ptr<FontInstance> const &font)
{
    auto ret = _doc.get_font(font);
    if (!ret) return false;
    auto const &[key, font_id] = *ret;
    if (key != last_font) {
        _tx.cmd_Tf(font_id, 1);
        last_font = key;
    }
    return true;
}

/**
 * Set the painting style, this is not applicable to clipping.
 */
void TextContext::set_paint_style(StyleMap const &map, SPStyle const *style, SPStyle const *context_style)
{
    // The gradients and patterns of a part of the text are fitted to all of it, as on the canvas.
    if (map.contains(SPAttr::FILL)) {
        if (auto color = _doc.get_paint(style->fill, context_style, {}, _frame)) {
            _tx.set_nonstroke(*color);
        }
    }
    if (map.contains(SPAttr::STROKE)) {
        if (auto color = _doc.get_paint(style->stroke, context_style, {}, _frame)) {
            _tx.set_stroke(*color);
        }
    }
    if (map.contains(SPAttr::STROKE_WIDTH)) {
        _tx.cmd_w(style->stroke_width.computed);
    }
    // A limit nobody set is 4 in SVG and 10 in PDF.
    if (map.contains(SPAttr::STROKE_MITERLIMIT) || (!style->stroke_miterlimit.set && !style->stroke.isNone())) {
        _tx.cmd_M(style->stroke_miterlimit.value);
    }
    if (map.contains(SPAttr::STROKE_LINECAP)) {
        _tx.cmd_J(get_linecap(style->stroke_linecap.computed));
    }
    if (map.contains(SPAttr::STROKE_LINEJOIN)) {
        _tx.cmd_j(get_linejoin(style->stroke_linejoin.computed));
    }
    if (map.contains(SPAttr::STROKE_DASHARRAY) || map.contains(SPAttr::STROKE_DASHOFFSET)) {
        auto values = pdf_dashes(*style);
        if (!values.empty()) {
            _tx.cmd_d(values.data(), values.size(), style->stroke_dashoffset.computed);
        } else if (_dashed) {
            _tx.cmd_d(solid_line.data(), solid_line.size(), 0);
        }
        _dashed = !values.empty();
    }
    // Transparent runs have already been left out. Span opacity belongs to
    // the enclosing group. Fill and stroke have separate alpha below.
    double const ca = layer_opacity(*style, false, context_style);
    double const CA = layer_opacity(*style, true, context_style);
    if (ca != last_ca || CA != last_CA) {
        auto gstate = capypdf::GraphicsState();
        gstate.set_ca(ca);
        gstate.set_CA(CA);
        last_ca = ca;
        last_CA = CA;
        _tx.cmd_gs(_doc.generator().add_graphics_state(gstate));
    }
}

// Even an ordinary operation explicitly selects both flags off. A text
// object can be drawn inside a form whose caller controls the initial gs.
void TextContext::set_operation(SPObject const *source, SPStyle const *style, SPStyle const *context_style,
                                bool stroke, bool scoped, bool path)
{
    if (_soft_mask) return;
    auto found = _doc._text_inks.find(source);
    auto ink = found == _doc._text_inks.end() ? nullptr : &found->second;
    auto mode = ink ? ink->mode : 1;
    auto flags = [&](bool active) {
        auto state = _doc.overprint_state(active, mode);
        if (path) _ctx.cmd_gs(state);
        else _tx.cmd_gs(state);
    };
    if (!scoped) {
        flags(false);
        return;
    }
    auto chosen = ink ? (stroke ? &ink->stroke : &ink->fill) : nullptr;
    bool active = chosen && chosen->has_value();
    auto select = [&](capypdf::Color &colour) {
        if (path) stroke ? _ctx.set_stroke(colour) : _ctx.set_nonstroke(colour);
        else if (stroke) _tx.set_stroke(colour);
        else _tx.set_nonstroke(colour);
    };
    if (active && (*chosen)->source == Ink::SourceSpace::DeviceCMYK) {
        auto const &c = (*chosen)->process;
        capypdf::Color colour;
        colour.set_cmyk(c[0], c[1], c[2], c[3]);
        select(colour);
    } else {
        SPIPaint const &p = stroke ? static_cast<SPIPaint const &>(style->stroke) : style->fill;
        if (auto colour = _doc.get_paint(p, context_style, {}, _frame)) select(*colour);
        if (active && (*chosen)->source == Ink::SourceSpace::Separation) {
            auto swatch = cast<SPGradient>(p.href->getObject());
            auto plate = _doc._plates.find(swatch->getAttribute("proof:ink"));
            if (plate == _doc._plates.end() || !plate->second.second) {
                active = false;
                _doc.report.add(ink->label, _("The ink could not be separated. Its preview colour was used without overprint."), Severity::Warning);
            }
        }
    }
    flags(active);
}

void TextContext::set_text_mode(CapyPDF_Text_Mode mode)
{
    if (last_text_mode != mode) {
        _tx.cmd_Tr(mode);
        last_text_mode = mode;
    }
}

void TextContext::finalize()
{
    _ctx.render_text_obj(_tx);
}

// Layout::Calculator::_outputLine appends glyphs in span order, as Layout::show also relies on.
// Bidirectional layout changes positions while keeping this order. All callers pass a reference into layout.spans().
static auto span_glyphs(Text::Layout const &layout, Text::Layout::Span const &span)
{
    return std::ranges::equal_range(layout.glyphs(), &span, {}, [&layout](Text::Layout::Glyph const &glyph) {
        return &glyph.span(&layout);
    });
}

/**
 * Render the text span into the text context.
 */
void TextContext::render_text(Text::Layout const &layout, Text::Layout::Span const &span)
{
    double prev_advance = 0.0;
    // PROOF: what the whole-thousandth adjustments written so far left out, carried into the
    // next, so that the glyphs of a sequence stay where the layout put them all along.
    double carry = 0.0;
    Geom::Affine prev_Tm;
    std::unique_ptr<capypdf::TextSequence> seq;

    for (auto const &glyph : span_glyphs(layout, span)) {
        if (!glyph.hidden) {
            auto Tm = glyph.transform(layout);
            auto delta = Tm * prev_Tm.inverse();
            auto tr = delta.translation();
            auto chars = glyph.characters(&layout);
            auto text = unicodeToUtf8(chars);

            // Our layout engine has a bug where CR/LFs are given an out of memory glyph code.
            if (chars.size() == 1 && (chars[0] == '\n' || chars[0] == '\r')) {
                continue; // We don't know why Glyphs would have this not set to hidden
            }

            // TODO: We could detect vertical text and support top-down progression and kerning
            // but this is not within the scope of this work so is left for a future adventure.

            // Each time the glyph position changes, we calculate it's change and if it's not
            // A simple progression we can control with kerning, we have to finish the sequence
            // and add a new transform for the next glyph.
            if (seq && delta.isTranslation() && Geom::are_near(tr[Geom::Y], Geom::EPSILON)) {
                // The kerning is the change in glyph position minus the glyph's advance.
                // This is because the transform is known-good and will position glyphs perfectly
                // But the kerning is *relative* to the glyph_width
                double const wanted = (tr[Geom::X] - prev_advance) * -1000 + carry;
                int const kerning = static_cast<int>(std::lround(wanted));
                carry = wanted - kerning;
                // Kerning is the left-ward shift in integer thous, negate for rightward shift;
                if (kerning != 0) {
                    seq->append_kerning(kerning);
                }
            } else {
                // Finish previous sequence
                if (seq) {
                    _tx.cmd_TJ(*seq);
                }
                // Start a new sequence of sequential glyphs
                seq = std::make_unique<capypdf::TextSequence>();
                carry = 0.0;
                _tx.cmd_Tm(Tm[0], Tm[1], Tm[2], Tm[3], Tm[4], Tm[5]);
            }

            if (chars.size() == 1) {
                // std::cout << "  seq->append_raw_glyph(" << glyph.glyph << ", '" << chars[0] << "');\n";
                seq->append_raw_glyph(glyph.glyph, chars[0]);
            } else if (chars.size() > 1) {
                // std::cout << "  seq->append_ligature_glyph(" << glyph.glyph << ", \"" << text.c_str() << "\");\n";
                seq->append_ligature_glyph(glyph.glyph, text.c_str());
            }

            prev_advance = span.font->Advance(glyph.glyph, false); // glyph.advance;
            prev_Tm = Tm;
        }
    }
    if (seq) {
        _tx.cmd_TJ(*seq);
    }
}

/**
 * Use the text object as a clipping mask in the PDF
 */
void DrawContext::clip_text_layout(Text::Layout const &layout)
{
    using Inkscape::Text::Layout;

    if (!layout.outputExists()) {
        return;
    }

    auto tx = TextContext(_doc, _ctx, _soft_mask);
    tx.set_text_mode(CAPY_TEXT_CLIP);

    auto &input_stream = layout.input_stream();
    for (Layout::Span const &span : layout.spans()) {
        auto text_source = dynamic_cast<Layout::InputStreamTextSource const *>(input_stream[span.in_input_stream_item]);
        if (!text_source || !Text::span_visible(*text_source) || span.line(&layout).hidden) {
            continue;
        }
        if (!span.font || !tx.try_set_font(span.font)) {
            _doc.report.error(_doc.current_object, _("Could not load font for text clipping."));
            continue;
        }
        tx.render_text(layout, span);
    }
    try {
        tx.finalize();
    } catch (std::exception const &err) {
        _doc.report.error(_doc.current_object, std::string(_("Text export failed: ")) + err.what());
    }
}

/**
 * PROOF: the lines of a span that is underlined, struck through and so on, as the canvas draws them.
 *
 * @arg lines - The lines, in the text's coordinates.
 * @arg source - The text of the span, which has the overprint of its paint.
 * @arg text_style - The span's style.
 */
void DrawContext::paint_text_lines(Geom::PathVector const &lines, SPObject const *source, SPStyle const &text_style,
                                   SPStyle const *context_style, SPItem const &item, PaintFrame const &frame)
{
    if (lines.empty()) return;
    auto const own = Text::Layout::decorationStyle(text_style);
    auto const found = _doc._text_inks.find(source);

    for (auto layer : get_paint_layers(own.get(), context_style)) {
        if (layer == PAINT_MARKERS) continue;
        bool const stroke = layer == PAINT_STROKE;
        // The line overprints with the letters when it has their paint.
        bool const same = stroke ? own->stroke == text_style.stroke : own->fill == text_style.fill;
        if (!same && found != _doc._text_inks.end() && (stroke ? found->second.stroke : found->second.fill)) {
            _doc.report.add(_doc.current_object, _("An underline or strikethrough has a colour of its own. Overprint was left off for it."),
                            Severity::Warning);
        }
        paint_text_line(lines, same ? source : nullptr, *own, stroke, context_style, item, frame);
    }
}

void DrawContext::paint_text_line(Geom::PathVector const &lines, SPObject const *source, SPStyle const &own, bool stroke,
                                  SPStyle const *context_style, SPItem const &item, PaintFrame const &frame)
{
    save_state();
    bool const layered = begin_layer(own, stroke, context_style, frame, [&](DrawContext &mask, PaintFrame const &there) {
        mask.paint_text_line(lines, source, own, stroke, context_style, item, there);
    });
    if (_soft_mask) {
        set_paint_style(_doc.paint_memory().get_all(&own), &own, context_style, frame);
    } else {
        TextContext(_doc, _ctx, false, &item, frame).set_operation(source, &own, context_style, stroke, true, true);
    }
    if (stroke) {
        _ctx.cmd_w(own.stroke_width.computed);
        _ctx.cmd_M(own.stroke_miterlimit.value);
        _ctx.cmd_J(CAPY_LC_BUTT);
        _ctx.cmd_j(CAPY_LJ_MITER);
        if (!item.style->stroke_dasharray.get_computed().empty() || inherits_dashes(item.style)) {
            _ctx.cmd_d(solid_line.data(), solid_line.size(), 0);
        }
        auto const pen = shows_even_stroke(item) ? pen_space(item) : Geom::identity();
        transform(pen.inverse());
        set_shape_pathvector(lines * pen);
        _ctx.cmd_s();
    } else {
        set_shape_pathvector(lines);
        _ctx.cmd_f();
    }
    if (layered) restore_state();
    restore_state();
}

// A filled run already has selectable text. A second copy would duplicate it on extraction.
// Keep the compound path for special pens, paints and stretched Tm (different stroke widths
// in Ghostscript and Poppler). Limit extraction to unambiguous left-to-right glyph clusters.
static bool live_stroke(Text::Layout const &layout, Text::Layout::Span const &span, SPStyle const &style,
                        SPItem const &item)
{
    if (!style.fill.isNone() || !style.stroke.isColor() || style.stroke.getColor().getOpacity() != 1 ||
        style.stroke.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL ||
        style.stroke.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE ||
        !(style.stroke_opacity.as_double() > 0 && style.stroke_opacity.as_double() < 1) ||
        !(style.stroke_width.computed > 0) || !style.stroke_dasharray.get_computed().empty() ||
        style.vector_effect.stroke || style.stroke_extensions.hairline || shows_even_stroke(item) ||
        span.direction != Text::Layout::LEFT_TO_RIGHT || span.block_progression != Text::Layout::TOP_TO_BOTTOM ||
        !(span.font_size > 0)) {
        return false;
    }

    std::optional<unsigned> previous;
    for (auto const &glyph : span_glyphs(layout, span)) {
        if (glyph.hidden) continue;
        auto const chars = glyph.characters(&layout);
        if (chars.size() == 1 && (chars[0] == '\n' || chars[0] == '\r')) continue;
        if (glyph.vertical_scale != 1 || !glyph.glyph || glyph.glyph > 0xffff || chars.empty() ||
            (previous && glyph.in_character <= *previous)) return false;
        previous = glyph.in_character;
    }
    return previous.has_value();
}

/**
 * PROOF: Paint the fill or the stroke of one span of text, in a state of its own (splits_text).
 *
 * @arg scoped - Whether some of the text overprints: every operation then chooses its colour and flags.
 */
void DrawContext::paint_text_span(Text::Layout const &layout, unsigned index, bool stroke, SPStyle const *context_style,
                                  SPItem const &item, PaintFrame const &frame, bool scoped)
{
    using Inkscape::Text::Layout;

    auto const &span = layout.spans()[index];
    auto const *src = static_cast<Layout::InputStreamTextSource const *>(layout.input_stream()[span.in_input_stream_item]);
    auto const *style = src->style;

    auto &memory = _doc.paint_memory();
    if (stroke && !_soft_mask && !scoped && !context_style && frame.cover && live_stroke(layout, span, *style, item)) {
        // Poppler darkens overlapping letters even with PDF text knockout. Stroke the run opaquely
        // and apply its alpha once to the isolated form. Separate runs still show through each other.
        GroupContext group(_doc, frame.cover);
        TextContext live(_doc, group._ctx, false);
        if (live.try_set_font(span.font)) {
            group.set_paint_style(memory.get_all(style), style, nullptr);
            live.set_operation(src->source, style, nullptr, true, false);
            live.set_text_mode(CAPY_TEXT_STROKE);
            live.render_text(layout, span);
            live.finalize();
            auto const id = _doc.generator().add_transparency_group(group._ctx);
            capypdf::GraphicsState alpha;
            alpha.set_ca(style->stroke_opacity.as_double());
            save_state();
            _ctx.cmd_gs(_doc.generator().add_graphics_state(alpha));
            _ctx.cmd_Do(id);
            restore_state();
            return;
        }
    }
    // A span in a new transparency group cannot rely on the caller's colours or pen.
    auto style_map = _soft_mask || (_form && !_save_depth) ? memory.get_all(style) : memory.get_changes(style);
    style_map.erase(SPAttr::STROKE_DASHARRAY);
    style_map.erase(SPAttr::STROKE_DASHOFFSET);
    style_map.erase(SPAttr::STROKE_MITERLIMIT);
    if (scoped) {
        // set_operation selects the actual colour, including the reset
        // from a direct CMYK operation to ordinary colour management.
        style_map.erase(SPAttr::FILL);
        style_map.erase(SPAttr::STROKE);
    }
    save_state();
    set_paint_style(style_map, style, context_style, frame);
    bool const layered = begin_layer(*style, stroke, context_style, frame, [&](DrawContext &mask, PaintFrame const &there) {
        mask.paint_text_span(layout, index, stroke, context_style, item, there, false);
    });

    TextContext tx(_doc, _ctx, _soft_mask, &item, frame);
    if (stroke) {
        tx.set_operation(src->source, style, context_style, true, scoped, true);
        set_dashes(style);
        _ctx.cmd_M(style->stroke_miterlimit.value);
        auto const pen = !shows_even_stroke(item) || style->vector_effect.stroke || style->stroke_extensions.hairline
                       ? Geom::identity() : pen_space(item);
        Geom::PathVector letters;
        for (auto const &glyph : span_glyphs(layout, span)) {
            if (glyph.hidden) continue;
            auto chars = glyph.characters(&layout);
            if (chars.size() == 1 && (chars[0] == '\n' || chars[0] == '\r')) continue;
            if (auto path = span.font->PathVector(glyph.glyph)) {
                for (auto const &part : *path * (glyph.transform(layout) * pen)) {
                    if (!part.empty()) letters.push_back(part);
                }
            } else {
                _doc.report.error(_doc.current_object, _("Could not get a letter outline for the stroke."));
            }
        }
        // A run of only spaces has nothing to stroke.
        if (!letters.empty()) {
            transform(pen.inverse());
            set_shape_pathvector(letters);
            _ctx.cmd_S();
        }
    } else if (tx.try_set_font(span.font)) {
        tx.set_operation(src->source, style, context_style, false, scoped);
        tx.render_text(layout, span);
        tx.finalize();
    } else {
        _doc.report.error(_doc.current_object, _("Could not load font for PDF export."));
    }
    if (layered) restore_state();
    restore_state();
}

// Check the actual paths on both live paint routes. Computing them again
// can involve fitting both sides of the line to a long curved baseline.
static Text::Layout::Decoration checked_decoration(Text::Layout const &layout, unsigned index,
                                                   Document &doc, bool &check)
{
    auto lines = layout.decoration(index);
    if (check && Text::missing_path_decoration(layout, index, &lines)) {
        report_missing_path_decoration(doc.current_object, doc.report);
        check = false;
    }
    return lines;
}

// A single SVG span may produce many layout spans, including across lines. Paint
// all its children into one isolated form before applying opacity to the result.
// Even equal opacities on adjacent siblings must composite independently.
void DrawContext::paint_opacity_spans(Text::Layout const &layout, SPItem const &item,
                                      PaintFrame const &frame, bool split, SPStyle const *context_style)
{
    using Inkscape::Text::Layout;
    struct Group {
        SPObject const *owner;
        std::unique_ptr<GroupContext> context;
    };
    std::vector<Group> groups;
    auto target = [&]() -> DrawContext & { return groups.empty() ? *this : *groups.back().context; };
    auto close_to = [&](std::size_t depth) {
        while (groups.size() > depth) {
            auto const *owner = groups.back().owner;
            auto const id = _doc.generator().add_transparency_group(groups.back().context->_ctx);
            groups.pop_back();
            target().paint_group(id, owner->style);
        }
    };
    PaintFrame const local{frame.box, frame.cover, Geom::identity()};
    bool check_lines = Text::has_curved_text_path(item);
    for (unsigned i = 0; i < layout.spans().size(); ++i) {
        auto const &span = layout.spans()[i];
        auto const *entry = layout.input_stream()[span.in_input_stream_item];
        auto src = dynamic_cast<Layout::InputStreamTextSource const *>(entry);
        if (!src || span.line(&layout).hidden || !Text::span_paints(*src)) continue;
        auto const *style = src->style;
        auto layers = get_paint_layers(style, context_style);
        std::erase(layers, PAINT_MARKERS);
        auto const lines = checked_decoration(layout, i, _doc, check_lines);
        bool const letters = !layers.empty() && std::ranges::any_of(span_glyphs(layout, span), [&](auto const &glyph) {
            if (glyph.hidden) return false;
            auto const chars = glyph.characters(&layout);
            return !chars.empty() && !(chars.size() == 1 && (chars[0] == '\n' || chars[0] == '\r'));
        });
        if (!letters && lines.under.empty() && lines.over.empty()) continue;

        auto const owners = Text::span_opacity_groups(*style);
        std::size_t common = 0;
        while (common < groups.size() && common < owners.size() && groups[common].owner == owners[common]) ++common;
        close_to(common);
        for (auto depth = common; depth < owners.size(); ++depth) {
            groups.push_back({owners[depth], std::make_unique<GroupContext>(_doc, frame.cover)});
        }

        auto &out = target();
        auto const &here = groups.empty() ? frame : local;
        out.paint_text_lines(lines.under, src->source, *style, context_style, item, here);
        if (letters) {
            if (!span.font) {
                _doc.report.error(_doc.current_object, _("Could not load font for PDF export."));
            } else if (!split && layers.size() == 1) {
                // Keep an ordinary stroke-only run selectable too. Finish the text
                // object before placing another form or drawing a decoration.
                bool const stroke = layers.front() == PAINT_STROKE;
                TextContext tx(_doc, out._ctx, false, &item, here);
                if (tx.try_set_font(span.font)) {
                    out.save_state();
                    tx.set_paint_style(_doc.paint_memory().get_all(style), style, context_style);
                    tx.set_operation(src->source, style, context_style, stroke, false);
                    tx.set_text_mode(stroke ? CAPY_TEXT_STROKE : CAPY_TEXT_FILL);
                    tx.render_text(layout, span);
                    tx.finalize();
                    out.restore_state();
                } else {
                    _doc.report.error(_doc.current_object, _("Could not load font for PDF export."));
                }
            } else {
                // A filled glyph is already live. Stroke its outline in the same
                // form so the fill and the pen overlap before the group fades.
                for (auto layer : layers) {
                    out.paint_text_span(layout, i, layer == PAINT_STROKE, context_style, item, here, false);
                }
            }
        }
        out.paint_text_lines(lines.over, src->source, *style, context_style, item, here);
    }
    close_to(0);
}

/**
 * Paint the given layout into the PDF document Drawing content.
 *
 * @arg layout - The Inkscape Text::Layout (libnrtype) to add to the PDF.
 */
void DrawContext::paint_text_layout(Text::Layout const &layout, SPStyle const *context_style, SPItem const &item)
{
    using Inkscape::Text::Layout;

    if (!layout.outputExists()) {
        return;
    }

    bool const split = splits_text(item);
    auto const frame = frame_of(item);
    auto const &input = layout.input_stream();
    auto const &spans = layout.spans();
    if (!_soft_mask && spans.size() > 1 && Text::has_curved_text_path(item)) {
        check_path_decoration_gaps(layout, _doc.current_object, _doc.report);
    }
    // A gs can change between two otherwise identical spans. Do not inherit
    // the preceding operation's flags, or its forced device coordinates.
    bool const scoped = std::any_of(input.begin(), input.end(), [&](auto entry) {
        auto match = _doc._text_inks.find(entry->source);
        return match != _doc._text_inks.end() && (match->second.fill || match->second.stroke);
    });
    // A clone can inherit a solid colour or take it from the caller's style.
    if (!_soft_mask && !scoped && frame.cover && !frame.cover->hasZeroArea(0) &&
        std::isfinite(frame.cover->area()) && Text::simple_span_opacity(layout)) {
        return paint_opacity_spans(layout, item, frame, split, context_style);
    }
    check_text_opacity(layout, _doc.current_object, _doc.report);
    auto tx = TextContext(_doc, _ctx, _soft_mask, &item, frame);

    // Copy the paint style memory as the entire text block has a continuous style which does
    // inherit from what was set just before this call, but may also modify styles in a linear fashion.
    StyleMemory text_paint_memory = _doc.paint_memory();
    auto paint = [&](unsigned index, int pass) {
        auto const &span = spans[index];
        auto src = dynamic_cast<Layout::InputStreamTextSource const *>(input[span.in_input_stream_item]);
        if (!src || span.line(&layout).hidden || !Text::span_paints(*src)) return;

        auto style = src->style;
        auto layers = get_paint_layers(style, context_style);
        if (pass >= 0) {
            auto const &order = style->paint_order.get_layers();
            bool const reverse = std::ranges::find(order, SP_CSS_PAINT_ORDER_STROKE) <
                                 std::ranges::find(order, SP_CSS_PAINT_ORDER_FILL);
            auto wanted = (pass == 1) != reverse ? PAINT_STROKE : PAINT_FILL;
            if (std::find(layers.begin(), layers.end(), wanted) == layers.end()) return;
            layers = {wanted};
        }
        if (!split) {
            auto style_map = text_paint_memory.get_changes_and_remember(style);
            if (scoped) {
                // set_operation selects the actual colour, as in paint_text_span.
                style_map.erase(SPAttr::FILL);
                style_map.erase(SPAttr::STROKE);
            }
            tx.set_paint_style(style_map, style, context_style);
        }
        if (!span.font || (!split && !tx.try_set_font(span.font))) {
            _doc.report.error(_doc.current_object, _("Could not load font for PDF export."));
            return;
        }
        if (src->source && !_doc._text_inks.contains(src->source)) {
            auto carrier = is<SPString>(src->source) ? src->source->parent : src->source;
            auto flags = Ink::PaintResolver::instance_overprint(*carrier);
            if (flags.fill || flags.stroke) {
                _doc.report.add(_doc.current_object + " “" + Glib::ustring(src->text_begin, src->text_end).raw() + "”",
                                _("Overprint in a paint or mask definition was left off in the PDF."), Severity::Warning);
            }
        }
        for (auto layer : layers) {
            if (layer == PAINT_MARKERS) continue;
            bool const stroke = layer == PAINT_STROKE;
            if (split) {
                paint_text_span(layout, index, stroke, context_style, item, frame, scoped);
                continue;
            }
            tx.set_operation(src->source, style, context_style, stroke, scoped);
            tx.set_text_mode(stroke ? CAPY_TEXT_STROKE : CAPY_TEXT_FILL);
            tx.render_text(layout, span);
        }
    };

    // The letters are one text object. The lines under them come before it, those through them after.
    std::vector<Layout::Decoration> lines;
    auto paint_lines = [&](bool under) {
        for (std::size_t i = 0; i < lines.size(); ++i) {
            auto src = dynamic_cast<Layout::InputStreamTextSource const *>(input[spans[i].in_input_stream_item]);
            if (src) paint_text_lines(under ? lines[i].under : lines[i].over, src->source, *src->style, context_style, item, frame);
        }
    };
    bool check_lines = !_soft_mask && Text::has_curved_text_path(item);
    for (unsigned i = 0; i < spans.size(); ++i) lines.push_back(checked_decoration(layout, i, _doc, check_lines));
    paint_lines(true);

    // Measured Illustrator order within a line. Keep unflagged layouts on
    // their original path. An explicit stroke-first reverses the two passes.
    for (std::size_t first = 0; first < spans.size();) {
        auto end = first + 1;
        while (end < spans.size() && &spans[end].line(&layout) == &spans[first].line(&layout)) ++end;
        for (auto i = first; i < end; ++i) paint(i, scoped ? 0 : -1);
        if (scoped) {
            for (auto i = first; i < end; ++i) paint(i, 1);
        }
        first = end;
    }

    if (!split) {
        try {
            tx.finalize();
        } catch (std::exception const &err) {
            _doc.report.error(_doc.current_object, std::string(_("Text export failed: ")) + err.what());
        }
    }
    paint_lines(false);
}

} // namespace Inkscape::Extension::Internal::PdfBuilder
