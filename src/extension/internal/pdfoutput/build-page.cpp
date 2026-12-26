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
#include <stdexcept>

#include "colors/color.h"
#include "colors/document-colors.h"
#include "colors/spaces/enum.h"
#include "object/sp-page.h"
#include "spot-ink.h"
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
 * PROOF: draw the page's trim and registration marks in Registration, the ink that prints on every
 * plate, and its colour bar in the process inks. They are drawn on the page itself and in points, so
 * nothing in the document can scale them.
 */
void PageContext::paint_printer_marks(SPPage const &page)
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
    // The bar alone needs no Registration plate.
    if (!settings.trim && !settings.registration) return;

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
    if (settings.trim) {
        _ctx.cmd_w(settings.line_width);
        for (auto const &line : TrimMarks::lines(trim, bleed, settings.gap)) {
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
