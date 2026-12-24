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

#include "build-drawing.h"

#include <cmath>

#include "libnrtype/Layout-TNG.h"
#include "libnrtype/font-instance.h"
#include "style.h"
#include "object/sp-gradient.h"
#include "object/sp-string.h"
#include "object/even-stroke.h"
#include "object/sp-item.h"
#include "style-text.h"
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

TextContext::TextContext(Document &doc, capypdf::DrawContext &ctx, bool soft_mask)
    : _doc(doc)
    , _ctx(ctx)
    , _tx(ctx.text_new())
    , _soft_mask(soft_mask)
{}

// Because soft masks negate the use of draw opacities, we must fold them in.
std::optional<double> TextContext::get_softmask(double opacity) const
{
    if (_soft_mask) {
        return opacity;
    }
    return {};
}

/**
 * Set the text/font style, these are comment between clipping and painting.
 */
bool TextContext::set_text_style(std::shared_ptr<FontInstance> const &font, SPStyle *style)
{
    if (auto ret = _doc.get_font(font)) {
        auto &[key, font_id] = *ret;
        if (key != last_font) {
            // Transformation has consumed the font size
            _tx.cmd_Tf(font_id, 1); // style->font_size.computed);
            last_font = key;
        }
    } else {
        _doc.report.error(_doc.current_object, _("Could not load font for PDF export."));
        return false;
    }
    if (style->letter_spacing.set && style->letter_spacing.computed != last_letter_spacing) {
        _tx.cmd_Tc(style->letter_spacing.computed / 1000);
        last_letter_spacing = style->letter_spacing.computed;
    }
    return true;
}

/**
 * Set the painting style, this is not applicable to clipping.
 */
void TextContext::set_paint_style(StyleMap const &map, SPStyle const *style, SPStyle const *context_style)
{
    // NOTE: The pattern and gradients applied to tspans are currently not positioned correctly
    // but this bug is left in because it is not trivial to fix and is not possible to make an
    // SVG with the senario using Inkscape at the present time.
    if (map.contains(SPAttr::FILL)) {
        if (auto color = _doc.get_paint(style->fill, context_style, get_softmask(style->fill_opacity.as_double()))) {
            _tx.set_nonstroke(*color);
        }
    }
    if (map.contains(SPAttr::STROKE)) {
        if (auto color = _doc.get_paint(style->stroke, context_style, get_softmask(style->stroke_opacity.as_double()))) {
            _tx.set_stroke(*color);
        }
    }
    if (map.contains(SPAttr::STROKE_WIDTH)) {
        _tx.cmd_w(style->stroke_width.computed);
    }
    if (map.contains(SPAttr::STROKE_MITERLIMIT)) {
        _tx.cmd_M(style->stroke_miterlimit.value);
    }
    if (map.contains(SPAttr::STROKE_LINECAP)) {
        _tx.cmd_J(get_linecap(style->stroke_linecap.computed));
    }
    if (map.contains(SPAttr::STROKE_LINEJOIN)) {
        _tx.cmd_j(get_linejoin(style->stroke_linejoin.computed));
    }
    if (map.contains(SPAttr::STROKE_DASHARRAY)) {
        auto values = style->stroke_dasharray.get_computed();
        if (values.size() > 1) {
            _tx.cmd_d(values.data(), values.size(), style->stroke_dashoffset.computed);
        }
    }
    if (!_soft_mask) {
        auto soft_mask = _doc.style_to_transparency_mask(style, nullptr);

        if (soft_mask || last_ca < 1.0 || last_CA < 1.0 || style->fill_opacity.as_double() < 1.0 || style->stroke_opacity.as_double() < 1.0) {
            auto gstate = capypdf::GraphicsState();
            if (soft_mask) {
                auto smask = capypdf::SoftMask(CAPY_SOFT_MASK_LUMINOSITY, *soft_mask);
                gstate.set_SMask(_doc.generator().add_soft_mask(smask));
                last_ca = 0.0; // Force new gstate for next tspan
                gstate.set_ca(1.0);
                gstate.set_CA(1.0);
            } else {
                gstate.set_ca(style->fill_opacity.as_double());
                gstate.set_CA(style->stroke_opacity.as_double());
                last_ca = style->fill_opacity.as_double();
                last_CA = style->stroke_opacity.as_double();
            }
            auto gsid = _doc.generator().add_graphics_state(gstate);
            _tx.cmd_gs(gsid);
        }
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
        if (path) _ctx.set_stroke(colour);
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
        if (auto colour = _doc.get_paint(p, context_style, {})) select(*colour);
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

    for (auto &glyph : layout.glyphs()) {
        if (glyph.hidden) {
            continue;
        }

        // If this glyph is in this span (this is bad)
        if (&glyph.span(&layout) == &span) {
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
        auto text_source = static_cast<Layout::InputStreamTextSource const *>(input_stream[span.in_input_stream_item]);
        if (text_source->Type() != Layout::InputStreamItemType::TEXT_SOURCE || span.line(&layout).hidden) {
            continue;
        }
        if (!span.font || !tx.set_text_style(span.font, text_source->style)) {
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

    // A stretched Tm with Tr 1 gives different pens in Ghostscript and
    // Poppler. Keep real text only for fills. Stroke the font curves as
    // one compound path per run so overlaps receive the alpha just once.
    bool const split = shows_even_stroke(item);
    auto pen = split ? pen_space(item) : Geom::identity();
    auto box = split ? item.geometricBounds() : Geom::OptRect{};
    auto tx = TextContext(_doc, _ctx, _soft_mask);

    // Copy the paint style memory as the entire text block has a continuous style which does
    // inherit from what was set just before this call, but may also modify styles in a linear fashion.
    StyleMemory text_paint_memory = _doc.paint_memory();

    auto const &input = layout.input_stream();
    auto const &spans = layout.spans();
    // A gs can change between two otherwise identical spans. Do not inherit
    // the preceding operation's flags, or its forced device coordinates.
    bool const scoped = !_soft_mask && std::any_of(input.begin(), input.end(), [&](auto entry) {
        auto match = _doc._text_inks.find(entry->source);
        return match != _doc._text_inks.end() && (match->second.fill || match->second.stroke);
    });
    auto paint = [&](Layout::Span const &span, int pass) {
        auto src = dynamic_cast<Layout::InputStreamTextSource const *>(input[span.in_input_stream_item]);
        if (!src || span.line(&layout).hidden) return;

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
        auto style_map = split ? _doc.paint_memory().get_changes(style)
                               : text_paint_memory.get_changes_and_remember(style);
        if (split) {
            style_map.erase(SPAttr::STROKE_DASHARRAY);
            style_map.erase(SPAttr::STROKE_MITERLIMIT);
        }
        if (scoped) {
            // set_operation selects the actual colour, including the reset
            // from a direct CMYK operation to ordinary colour management.
            style_map.erase(SPAttr::FILL);
            style_map.erase(SPAttr::STROKE);
        }
        if (!split) tx.set_paint_style(style_map, style, context_style);
        if (!span.font || (!split && !tx.set_text_style(span.font, style))) {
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
                save_state();
                set_paint_style(style_map, style, context_style, box);
                if (!_soft_mask) {
                    if (auto gs = _doc.get_shape_graphics_state(style)) _ctx.cmd_gs(*gs);
                }
                if (stroke) {
                    tx.set_operation(src->source, style, context_style, true, scoped, true);
                    auto dashes = style->stroke_dasharray.get_computed();
                    if (!dashes.empty()) _ctx.cmd_d(dashes.data(), dashes.size(), style->stroke_dashoffset.computed);
                    _ctx.cmd_M(style->stroke_miterlimit.value);
                    auto frame = style->vector_effect.stroke || style->stroke_extensions.hairline
                               ? Geom::identity() : pen;
                    Geom::PathVector letters;
                    for (auto const &glyph : layout.glyphs()) {
                        if (glyph.hidden || &glyph.span(&layout) != &span) continue;
                        auto chars = glyph.characters(&layout);
                        if (chars.size() == 1 && (chars[0] == '\n' || chars[0] == '\r')) continue;
                        if (auto path = span.font->PathVector(glyph.glyph)) {
                            for (auto const &part : *path * (glyph.transform(layout) * frame)) {
                                if (!part.empty()) letters.push_back(part);
                            }
                        } else {
                            _doc.report.error(_doc.current_object, _("Could not get a letter outline for the even stroke."));
                        }
                    }
                    // A run of only spaces has nothing to stroke.
                    if (!letters.empty()) {
                        if (!frame.isIdentity()) transform(frame.inverse());
                        set_shape_pathvector(letters);
                        _ctx.cmd_S();
                    }
                } else {
                    TextContext fill(_doc, _ctx, _soft_mask);
                    if (fill.set_text_style(span.font, style)) {
                        fill.set_operation(src->source, style, context_style, false, scoped);
                        fill.render_text(layout, span);
                        fill.finalize();
                    }
                }
                restore_state();
                continue;
            }
            tx.set_operation(src->source, style, context_style, stroke, scoped);
            tx.set_text_mode(stroke ? CAPY_TEXT_STROKE : CAPY_TEXT_FILL);
            tx.render_text(layout, span);
        }
    };

    // Measured Illustrator order within a line. Keep unflagged layouts on
    // their original path. An explicit stroke-first reverses the two passes.
    for (std::size_t first = 0; first < spans.size();) {
        auto end = first + 1;
        while (end < spans.size() && &spans[end].line(&layout) == &spans[first].line(&layout)) ++end;
        for (auto i = first; i < end; ++i) paint(spans[i], scoped ? 0 : -1);
        if (scoped) {
            for (auto i = first; i < end; ++i) paint(spans[i], 1);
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
}

} // namespace Inkscape::Extension::Internal::PdfBuilder
