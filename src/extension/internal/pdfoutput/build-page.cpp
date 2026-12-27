// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Provide a capypdf interface that understands 2geom, styles, etc.
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "build-page.h"

#include <2geom/circle.h>
#include <2geom/pathvector.h>
#include <array>
#include <stdexcept>
#include <string_view>

#include "colors/color.h"
#include "colors/document-colors.h"
#include "colors/spaces/enum.h"
#include "object/sp-page.h"
#include "spot-ink.h"
#include "svg/svg.h"
#include "trim-marks.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

namespace {

/// Full strength of a Separation, which the bundled C++ Color wrapper omits.
class RegistrationColor : public capypdf::Color
{
public:
    explicit RegistrationColor(CapyPDF_SeparationId ink)
    {
        auto const error = capy_color_set_separation(*this, ink, 1.0);
        if (error) throw capypdf::PdfException(capy_error_message(error));
    }
};

// A small set of strokes for the fixed page label. This keeps the
// imprint independent of installed fonts and of the document's type.
// Each character occupies a four by eight point cell, y down, with
// one point of space on either side and room for the descender.
Geom::PathVector const &information_glyph(char c)
{
    static constexpr std::string_view alphabet = "0123456789/.xpt ";
    static auto const glyphs = std::to_array<Geom::PathVector>({
        sp_svg_read_pathv("M2 0 C.45 0 0 1.65 0 4 S.45 8 2 8 S4 6.35 4 4 S3.55 0 2 0 Z"),
        sp_svg_read_pathv("M.35 1.6 L2.25 0 V8 M.5 8 H4"),
        sp_svg_read_pathv("M0 1.85 C.3 -.7 4 -.65 4 1.9 C4 4 1.25 5 0 8 H4"),
        sp_svg_read_pathv("M0 .25 H3.8 L1.45 3.6 C5.6 3.2 4.3 9.85 0 7.35"),
        sp_svg_read_pathv("M3.1 8 V0 L0 5.4 H4"),
        sp_svg_read_pathv("M3.8 .1 H.5 L.2 3.7 C4.9 1.4 5.25 10 0 7.55"),
        sp_svg_read_pathv("M3.6 .25 C1 -.65 0 2.55 0 5.35 C0 8.9 4 8.9 4 5.55 C4 2.7 .9 2.75 0 5"),
        sp_svg_read_pathv("M0 .1 H4 L1 8"),
        sp_svg_read_pathv("M2 3.8 C-.65 2.65 -.25 0 2 0 C4.25 0 4.65 2.65 2 3.8 "
                          "C-1.15 5.15 -.2 8 2 8 C4.2 8 5.15 5.15 2 3.8 Z"),
        sp_svg_read_pathv("M.4 7.75 C3 8.65 4 5.45 4 2.65 C4 -.9 0 -.9 0 2.45 C0 5.3 3.1 5.25 4 3"),
        sp_svg_read_pathv("M0 8 L4 0"),
        sp_svg_read_pathv("M2 7.55 V8"),
        sp_svg_read_pathv("M.5 2.6 L3.5 7.4 M.5 7.4 L3.5 2.6"),
        sp_svg_read_pathv("M.25 2.5 V10 M.25 4 C1.5 1.25 4 2.4 4 5.25 C4 8.1 1.5 9.25 .25 6.5"),
        sp_svg_read_pathv("M1.5 1 V6.35 Q1.5 8.6 3.65 7.8 M.1 2.75 H3.5"),
        Geom::PathVector{}
    });
    static_assert(glyphs.size() == alphabet.size());
    return glyphs.at(alphabet.find(c));
}

} // namespace

/**
 * Get the transformation for the given page.
 * 96 to 72 dpi plus flip y axis (for PDF) plus this page's translation in the SVG document.
 */
Geom::Affine PageContext::page_transform(Geom::Rect const &media_box)
{
    return Geom::Translate(-media_box.left(), -media_box.top())
           // Flip the Y-Axis because PDF is bottom-left
           * Geom::Affine(1.0, 0.0, 0.0, -1.0, 0.0, media_box.height())
           // Resize from SVG's 96dpi to PDF's 72dpi
           * px2pt;
}

PageContext::PageContext(Document &doc, SPPage const *page)
    : DrawContext(doc, doc.generator().new_page_context(), false)
    , page_tr(page_transform(doc.page_media(*page)))
{
    set_pagebox(CAPY_BOX_MEDIA, doc.page_media(*page));
}

void PageContext::set_pagebox(CapyPDF_Page_Box type, Geom::Rect const &size)
{
    // Page boxes are not affected by the cm transformations so must be transformed first
    auto box = size * page_tr;

    if (type == CAPY_BOX_MEDIA && !Geom::are_near(box.corner(0), {0.0, 0.0})) {
        // The specification technically allows non-zero media boxes, but lots of PDF
        // readers get very grumpy if you do this. Including Inkscape's own importer.
        std::cerr << "The media box must start at 0,0, found " << box.left() << ", " << box.top() << "\n";
    }

    page_props.set_pagebox(type, box.left(), box.top(), box.right(), box.bottom());
};

/**
 * PROOF: the colour space the page's transparency is composited in: the page group's /CS,
 * which groups without one of their own inherit. Without it the reader chooses, most often
 * RGB, and opacity and blend modes over CMYK inks come out differently from Illustrator, whose
 * pages of a CMYK document name DeviceCMYK (not isolated, not knockout).
 */
void PageContext::set_blending_space(CapyPDF_Device_Colorspace space)
{
    capypdf::TransparencyGroupProperties group;
    group.set_CS(space);
    group.set_I(false);
    group.set_K(false);
    page_props.set_transparency_group_properties(group);
}

/**
 * Paint the entire canvas as a transparency group.
 *
 * @arg clip - All of the canvas to show, in document coordinates. Without one it shows up to the media box.
 */
void PageContext::paint_drawing(CapyPDF_TransparencyGroupId drawing_id, Geom::Affine const &affine,
                                Geom::OptRect const &clip)
{
    if (clip) {
        _ctx.cmd_q();
        set_clip_rectangle(*clip * page_tr);
    }
    paint_group(drawing_id, nullptr, affine * page_tr);
    if (clip) {
        _ctx.cmd_Q();
    }
}

/**
 * The page label, trim and bleed marks and registration targets print on every
 * plate. The colour bar uses individual process inks. Drawing directly
 * on the sheet in points keeps the marks independent of document scale.
 */
void PageContext::paint_printer_marks(SPPage const &page, unsigned number)
{
    if (!_doc._printer_marks) return;
    auto const &settings = *_doc._printer_marks;
    auto const trim = page.getDocumentRect();
    auto const bleed = _doc.page_bleed(page);
    if (settings.colour_bar) {
        auto const bar = TrimMarks::colour_bar(trim, bleed, settings) * page_tr;
        double x = bar.left();
        _ctx.cmd_q();
        for (auto const &[c, m, y, k] : TrimMarks::PATCHES) {
            // DeviceCMYK also in an RGB document, so each patch has just the ink it says.
            _ctx.cmd_k(c, m, y, k);
            _ctx.cmd_re(x, bar.top(), TrimMarks::PATCH, TrimMarks::PATCH);
            _ctx.cmd_f();
            x += TrimMarks::PATCH;
        }
        _ctx.cmd_Q();
    }
    // The bar alone needs no Registration plate, nor do bleed marks on a page without bleed.
    auto const bleed_marks = TrimMarks::bleed_lines(trim, bleed, settings);
    if (!settings.trim && !settings.registration && !settings.info_pages && bleed_marks.empty()) return;

    using Colors::Space::Type;
    // The two definitions Document::ink_plate takes for Registration.
    auto const alternate = Colors::DocumentColors::mode(page.document) == Type::CMYK
                               ? Colors::Color(Type::CMYK, {1.0, 1.0, 1.0, 1.0})
                               : Colors::Color(Type::RGB, {0.0, 0.0, 0.0});
    auto const plate = _doc.ink_plate(SpotInk::Ink{"All", alternate}, page.document);
    if (!plate) {
        throw std::runtime_error("The PDF backend cannot write the printer's marks in Registration.");
    }
    RegistrationColor color(*plate);
    auto draw_line = [this](Geom::Point const &from, Geom::Point const &to) {
        _ctx.cmd_m(from.x(), from.y());
        _ctx.cmd_l(to.x(), to.y());
    };

    _ctx.cmd_q();
    _ctx.set_stroke(color);
    _ctx.cmd_J(CAPY_LC_BUTT);
    if (settings.trim || !bleed_marks.empty()) {
        _ctx.cmd_w(settings.line_width);
        if (settings.trim) {
            for (auto const &line : TrimMarks::lines(trim, bleed, settings)) {
                draw_line(line[0] * page_tr, line[1] * page_tr);
            }
        }
        for (auto const &line : bleed_marks) {
            draw_line(line[0] * page_tr, line[1] * page_tr);
        }
        _ctx.cmd_S();
    }
    if (settings.registration) {
        _ctx.cmd_w(TrimMarks::TARGET_WEIGHT);
        Geom::Point const across(TrimMarks::TARGET_REACH, 0), up(0, TrimMarks::TARGET_REACH);
        for (auto const &target : TrimMarks::targets(trim, bleed, settings)) {
            auto const center = target * page_tr;
            set_shape_pathvector(Geom::PathVector(Geom::Path(Geom::Circle(center, TrimMarks::TARGET_RADIUS))));
            draw_line(center - across, center + across);
            draw_line(center - up, center + up);
        }
        _ctx.cmd_S();
    }
    if (settings.info_pages) {
        auto const label = TrimMarks::page_information(trim, number, settings.info_pages);
        auto const center = TrimMarks::information_strip(trim, bleed, settings).midpoint() * page_tr;
        double x = center.x() - label.size() * TrimMarks::INFO_ADVANCE / 2 + 1;
        _ctx.cmd_w(0.75);
        _ctx.cmd_J(CAPY_LC_ROUND);
        _ctx.cmd_j(CAPY_LJ_ROUND);
        for (auto c : label) {
            auto const tr = Geom::Scale(1, -1) * Geom::Translate(x, center.y() + 4);
            set_shape_pathvector(information_glyph(c) * tr);
            x += TrimMarks::INFO_ADVANCE;
        }
        _ctx.cmd_S();
    }
    _ctx.cmd_Q();
}

/**
 * Finalise the page and add any page properties.
 */
void PageContext::finalize()
{
    _ctx.set_custom_page_properties(page_props);
}

/**
 * Add any saved anchors (currently cached in the Document) to this page.
 *
 * @arg page - Limit the anchors to the bounds of just this page.
 */
void PageContext::add_anchors_for_page(SPPage const *page)
{
    for (CapyPDF_AnnotationId aid : _doc.get_anchors_for_page(page)) {
        _ctx.annotate(aid);
    }
}

/**
 * Add the created annotation to the page.
 */
void PageContext::annotate(CapyPDF_AnnotationId aid)
{
    _ctx.annotate(aid);
}

} // namespace Inkscape::Extension::Internal::PdfBuilder
