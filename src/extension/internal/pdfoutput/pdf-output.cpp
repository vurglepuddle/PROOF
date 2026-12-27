// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Provide a capypdf exporter for Inkscape
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "pdf-output.h"

#ifdef HAVE_CONFIG_H
#include "config.h" // HAVE_POPPLER_CAIRO
#endif

#include <cerrno>
#include <glib/gstdio.h>
#include <stdexcept>
#include <string_view>
#include <utility>
#ifdef PROOF_CAPYPDF_PDF17
#include "3rdparty/capypdf-version.h"
#endif

#include "build-document.h"
#include "build-page.h"
#include "export-outlines.h"
#include "colors/document-colors.h"
#include "colors/cms/profile.h"
#include "colors/spaces/cms.h"
#include "extension/ink-conflicts.h"
#include "colors/spaces/enum.h"
#include "document.h"
#include "extension/db.h"
#include "extension/internal/latex-text-renderer.h"
#include "extension/output.h"
#include "extension/system.h"
#include "inkscape-version.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/stroke-measure.h"
#include "page-manager.h"
#include "preferences.h"
#include "util/scope_exit.h"
#include "rdf.h"
#include "ui/dialog/export-file.h"
#include "ui/dialog/export-pdf-dialog.h"

namespace Inkscape::Extension::Internal {

namespace PdfBuilder::PageBleed {

Choice read(Output const &output)
{
    auto const id = output.get_id();
    if (!id || std::string_view(id) != "org.inkscape.output.pdf.capypdf" ||
        output.get_param_optiongroup_is("textToPath", "LaTeX") || output.get_param_bool("usePageBleed", true)) {
        return std::nullopt;
    }
    Sides sides;
    for (std::size_t i = 0; i < sides.size(); ++i) {
        sides[i] = points(output.get_param_float(KEYS[i], 0));
    }
    return sides;
}

Geom::Rect bounds(SPPage const &page, Choice const &choice)
{
    // getDocumentRect includes the viewBox scale, including on bare pages.
    return choice ? expand(page.getDocumentRect(), *choice) : page.getDocumentBleed();
}

static bool reduced(Geom::Rect const &actual, Geom::Rect const &saved)
{
    // Ignore sub-pixel rounding when a document distance was converted
    // back from user units. A wider override does not omit any bleed.
    constexpr double eps = 1e-7;
    return actual.left() > saved.left() + eps || actual.top() > saved.top() + eps ||
           actual.right() < saved.right() - eps || actual.bottom() < saved.bottom() - eps;
}

} // namespace PdfBuilder::PageBleed

void report_uneven_strokes(SPDocument &doc, ExportReport &report)
{
    measure_strokes(*doc.getRoot(), [&](SPItem &owner, PrintedStroke const &pen) {
        if (!pen.uneven()) return;
        auto name = owner.getId() ? owner.getId() : owner.defaultLabel();
        auto prefix = pen.resource ? _("Stroke in a marker, pattern or mask. ") : _("Stroke. ");
        report.add(name, prefix + pen.description(), Severity::Warning);
    });
}

void PdfBuilder::DocumentGenerator::set_press_intent(Ink::ProfileRef const &bytes, std::string_view description)
{
#ifdef PROOF_CAPYPDF_PDF17
    auto id = add_icc_profile(reinterpret_cast<char const *>(bytes->data()), bytes->size(), 4);
    capypdf::proof::set_press_intent(*this, id, description);
#else
    throw std::runtime_error("The PDF backend cannot write the press profile.");
#endif
}

// The dialog uses its own short-lived snapshot. The writer reuses the
// bytes captured by prepare_overprint for this particular document.
static PdfOutput::OutputIntent inspect_output_intent(SPDocument &doc, Ink::Detail::Sources &profiles)
{
    using Kind = PdfOutput::OutputIntent::Kind;
    if (Colors::DocumentColors::mode(&doc) != Colors::Space::Type::CMYK) return {Kind::RGB, {}};
    auto space = Colors::DocumentColors::assignedSpace(&doc);
    if (!space || space->getComponentType() != Colors::Space::Type::CMYK ||
        space->getProfile()->getProfileClass() != cmsSigOutputClass || !profiles.freeze(space->getProfile())) {
        return {Kind::NoPress, {}};
    }
    auto name = space->getProfile()->getName();
    return {PdfOutput::supports_pdf17() ? Kind::Press : Kind::Unsupported, name.empty() ? "Custom" : name};
}

PdfOutput::OutputIntent PdfOutput::output_intent(SPDocument &doc)
{
    Ink::Detail::Sources profiles;
    return inspect_output_intent(doc, profiles);
}

void PdfBuilder::Document::add_output_intent(SPDocument &doc)
{
    using Kind = PdfOutput::OutputIntent::Kind;
    auto const intent = inspect_output_intent(doc, _profiles);
    if (intent.kind == Kind::RGB) return;
    if (intent.kind == Kind::NoPress || !_press) {
        report.add("(document)", _("No press is specified. Assign a CMYK print profile to include it in the PDF."),
                   Severity::Warning);
        return;
    }
    _gen.set_press_intent(_press, intent.name);
}

bool PdfOutput::supports_pdf17()
{
#ifdef PROOF_CAPYPDF_PDF17
    return true;
#else
    return false;
#endif
}

bool PdfOutput::check(Inkscape::Extension::Extension *)
{
    return Inkscape::Extension::db.get("org.inkscape.output.pdf.capypdf");
}

std::optional<bool> PdfOutput::output_prefs(Inkscape::Extension::Output *module, bool settings)
{
    auto const view = settings ? nullptr : std::exchange(_view_choice, nullptr);
    return UI::Dialog::export_pdf_dialog(*module, settings, view, std::exchange(_dialog_document, nullptr));
}

PdfOutput::DialogDocument::DialogDocument(Inkscape::Extension::Output *output, SPDocument *document)
{
    if (!output) return;
    _pdf = dynamic_cast<PdfOutput *>(output->get_imp());
    if (_pdf) _previous = std::exchange(_pdf->_dialog_document, document);
}

PdfOutput::DialogDocument::~DialogDocument()
{
    if (_pdf) _pdf->_dialog_document = _previous;
}

PdfOutput::ViewAfterSaving::ViewAfterSaving(Inkscape::Extension::Output *output)
{
    if (!output || std::string_view(output->get_id()) != "org.inkscape.output.pdf.capypdf") return;
    _pdf = dynamic_cast<PdfOutput *>(output->get_imp());
    if (_pdf) _previous = std::exchange(_pdf->_view_choice, &_requested);
}

PdfOutput::ViewAfterSaving::~ViewAfterSaving()
{
    if (_pdf) _pdf->_view_choice = _previous;
}

PdfOutput::AreaExport::AreaExport(Inkscape::Extension::Output &output, bool area)
    : _pdf(dynamic_cast<PdfOutput *>(output.get_imp()))
{
    if (_pdf) _previous = std::exchange(_pdf->_area_export, area);
}

PdfOutput::AreaExport::~AreaExport()
{
    if (_pdf) _pdf->_area_export = _previous;
}

/**
 * Save the PDF file
 */
void PdfOutput::save(Inkscape::Extension::Output *mod, SPDocument *doc, char const *filename)
{
    bool const pdf_export = std::string_view(mod->get_id()) == "org.inkscape.output.pdf.capypdf";
    bool const latex = pdf_export && mod->get_param_optiongroup_is("textToPath", "LaTeX");
    // One LaTeX picture describes one sheet. Its graphics references cannot
    // represent separate artboards. Check the actual export copy before
    // opening either file, after any per-artboard selection has been made.
    if (latex && doc->getPageManager().getPageCount() > 1) {
        throw std::runtime_error(_("A LaTeX overlay requires a single artboard. Use File > Export to create "
                                   "a pair of files per artboard, or embed text to save one PDF."));
    }
    // Neither postprocessing step applies to the page inside an Illustrator file or a LaTeX pair.
    bool const standalone = pdf_export && !latex;
    bool const thumbnails = standalone && mod->get_param_bool("embedThumbnails", false);
    bool const web = standalone && mod->get_param_bool("fastWebView", false);
    if (!thumbnails && !web) {
        write_pdf(mod, doc, filename, false, false);
        return;
    }

    auto refuse = [&](std::string const &reason) {
        mod->export_report.error("(document)", reason);
        throw Inkscape::Extension::Output::save_failed();
    };
    auto unsaved = [&] {
        mod->export_report.written = false;
        mod->export_report.error("(document)", _("The PDF was not saved. Any existing file was left unchanged."));
    };
    try {
        // Written beside the file and put in its place only when whole, so a failure leaves any file
        // that was there as it was. CapyPDF first writes to the same name with .pdf~ for its last
        // extension, so this one ends in .pdf to make that name as unique.
        std::string part, draft, optimized;
        auto cleanup = scope_exit([&] {
            for (auto path : {&part, &draft, &optimized}) {
                if (!path->empty()) g_unlink(path->c_str());
            }
        });
        auto reserve = [&](std::string &path) {
            std::string name = std::string(filename) + ".proof-XXXXXX.pdf";
            int const fd = g_mkstemp(name.data());
            if (fd < 0) refuse(_("The PDF could not be written beside its destination."));
            path = std::move(name);
            if (!g_close(fd, nullptr)) refuse(_("The PDF could not be written beside its destination."));
        };
        reserve(part);
        draft = part + "~";
        // Close the finished page, its placed art, inks and thumbnails before linearizing.
        write_pdf(mod, doc, part.c_str(), thumbnails, true);
        if (web) {
            if (mod->export_report.has_errors() || !mod->export_report.written) {
                refuse(_("Fast Web View requires a complete PDF without export errors."));
            }
            reserve(optimized);
            if (export_test_failure("linearize", "(document)")) refuse("Injected Fast Web View failure.");
            optimize_for_web(part, optimized);
        }
        auto &ready = web ? optimized : part;
        if (g_rename(ready.c_str(), filename) != 0) {
            int const why = errno;
            refuse(std::string(_("The new PDF could not be put in place. The old file may be open or protected.")) +
                   " (" + g_strerror(why) + ")");
        }
        ready.clear();
    } catch (std::exception const &ex) {
        mod->export_report.error("(document)", ex.what());
        unsaved();
        throw Inkscape::Extension::Output::save_failed();
    } catch (...) {
        unsaved();
        throw;
    }
}

void PdfOutput::write_pdf(Inkscape::Extension::Output *mod, SPDocument *doc, char const *filename,
                          bool thumbnails, bool staged)
{
    // Good for this save only, also when it fails.
    // Output::save has already converted stroked LaTeX runs on its copy.
    // A native Illustrator save has also started a report for the private
    // records. Carry the whole report through so a picture on both routes
    // is counted once and even a private-only warning keeps its grouping.
    bool const latex = mod->get_param_optiongroup_is("textToPath", "LaTeX");
    bool const native = std::string_view(mod->get_id()) == "org.inkscape.output.ai.native";
    if (!latex && !native) mod->export_report = {};
#ifdef PROOF_CAPYPDF_PDF17
    capypdf::proof::DocumentProperties opt;
#else
    capypdf::DocumentProperties opt;
#endif
    // Native Illustrator output admits only features compatible with PDF 1.7.
    // Select the engine's version before writing, rather than relabeling a PDF 2.0 file.
    if (mod->get_param_optiongroup_is("PDFversion", "PDF-1.7")) {
#ifdef PROOF_CAPYPDF_PDF17
        if (!opt.set_pdf17()) {
            throw std::runtime_error("The PDF version conflicts with its conformance mode.");
        }
#else
        throw std::runtime_error("This PDF backend cannot write Illustrator-compatible PDF 1.7.");
#endif
    }

    auto root = doc->getRoot();
    if (!root) {
        g_error("Couldn't save PDF, no document root");
        return;
    }

    if (char const *title = rdf_get_work_entity(doc, rdf_find_entity("title"))) {
        opt.set_title(title);
    }
    if (char const *author = rdf_get_work_entity(doc, rdf_find_entity("creator"))) {
        opt.set_author(author);
    }
    if (char const *subject = rdf_get_work_entity(doc, rdf_find_entity("description"))) {
        // Nothing to set yet.
    }
    if (char const *keywords = rdf_get_work_entity(doc, rdf_find_entity("subject"))) {
        // Nothing to set yet.
    }
    if (char const *copyright = rdf_get_work_entity(doc, rdf_find_entity("rights"))) {
        // Nothing to set yet.
    }

    auto creator =
        Glib::ustring::compose("Inkscape %1 (https://inkscape.org)", Inkscape::version_string_without_revision);
    opt.set_creator(creator.c_str());

    bool const pdf_export = std::string_view(mod->get_id()) == "org.inkscape.output.pdf.capypdf";
    bool const standalone = pdf_export && !latex;
    // Output::save supplies a copy. A combined export can get here
    // without going through the Export window's page selection.
    if (standalone && !_area_export) UI::Dialog::ExportPlanning::normalize_page_origin(*doc);
#ifdef PROOF_CAPYPDF_PDF17
    bool const compress_content = !standalone || mod->get_param_bool("compressContent", true);
    opt.set_content_compression(compress_content);
    opt.set_rgb_prediction(standalone && mod->get_param_bool("predictRgbImages", false));
#else
    bool const compress_content = true;
#endif
    auto pdf = PdfBuilder::Document(filename, opt);
#ifdef PROOF_CAPYPDF_PDF17
    if (standalone) {
        auto const target = [](std::string_view choice) {
            return choice == "300" ? 300 : choice == "150" ? 150 : choice == "96" ? 96 : 0;
        };
        PdfBuilder::Document::PngSettings rgb{target(mod->get_param_optiongroup("downsampleRgb"))};
        PdfBuilder::Document::PngSettings gray{target(mod->get_param_optiongroup("downsampleGray", "off"))};
#ifdef HAVE_JPEG
        auto const quality = [](std::string_view choice) {
            return choice == "95" ? 95 : choice == "80" ? 80 : choice == "60" ? 60 : 0;
        };
        rgb.jpeg_quality = quality(mod->get_param_optiongroup("jpegRgb", "off"));
        gray.jpeg_quality = quality(mod->get_param_optiongroup("jpegGray", "off"));
#endif
        pdf.set_png_picture_options(*doc, rgb, gray, mod->get_param_bool("monoPng1Bit", false));
        if (mod->get_param_bool("keepRetainedGrayIcc", false)) pdf.keep_retained_gray_icc(*doc);
    }
#endif
    if (pdf_export) {
        pdf.set_hyperlinks(mod->get_param_bool("preserveHyperlinks", true));
        pdf.set_layers(mod->get_param_bool("preserveLayers", true));
    }
    pdf.set_thumbnails(thumbnails);
    // The native page and the LaTeX overlay have their own coordinate
    // contract. Only standalone PDFs can omit bleed or add marks.
    auto const override_bleed = PdfBuilder::PageBleed::read(*mod);
    bool const custom_bleed = override_bleed && *override_bleed != PdfBuilder::PageBleed::Sides{};
    pdf.set_page_bleed(_area_export ? std::nullopt : override_bleed);
    pdf.report = std::move(mod->export_report);
    mod->export_report = {};
    if (custom_bleed && _area_export) {
        pdf.report.add("(document)", _("Custom bleed was left out. Choose an artboard to include it."), Severity::Warning);
    }
    pdf.missing_link_action = mod->missing_link_action;
    auto return_report = scope_exit([&] { mod->export_report = pdf.report; });
    report_ink_conflicts(pdf.report, *doc);
    report_uneven_strokes(*doc, pdf.report);
    pdf.set_pdf17(mod->get_param_optiongroup_is("PDFversion", "PDF-1.7"));
    if (mod->get_param_bool("blurToBitmap")) {
        pdf.set_filter_resolution(mod->get_param_int("resolution"));
    }
    bool const strokes = std::string_view(mod->get_id()) == "org.inkscape.output.pdf.capypdf" &&
                         mod->get_param_bool("strokesToPath");
    PdfBuilder::outline_for_export(doc, mod->get_param_optiongroup_is("textToPath", "paths"), strokes, &pdf.report);
    pdf.prepare_overprint(*doc, native);
    pdf.add_output_intent(*doc);
    if (latex) {
        pdf.set_text_enabled(false);
        auto const page = doc->getPageManager().getFirstPage();
        LaTeXSheet sheet{page ? pdf.page_media(*page)
                              : Geom::Rect::from_xywh(Geom::Point(0, 0), doc->getDimensions())};
        if (!latex_render_document_text_to_file(doc, filename, true, &sheet)) {
            throw Inkscape::Extension::Output::save_failed();
        }
        if (sheet.interleaved) {
            pdf.report.add("(document)", _("Some graphics may appear behind LaTeX text because the PDF contains "
                                           "all graphics on one page. Embed text or convert it to paths to keep "
                                           "the stacking order."), Severity::Warning);
        }
    }

    // Step 1. Render EVERYTHING in the document out to a single PDF TransparencyGroup
    // This allows the page "positions" to be stored by the offset of the group.
    auto group_ctx = PdfBuilder::ItemContext(pdf, root);
    auto drawing_id = pdf.add_group(group_ctx);

    // FUTURE: If in the future we want PDF files where the items on a page are rendered only
    // in the group for that page, then we have two mechanisms for page separation.
    //   a. Find out if two pages share the same objects, and if they do, use the same root-group
    //   b. Find out if an object is shared by two pages and force it to use a transparency group
    //      at the most useful level. i.e. all children are shared thus share the parent group.

    // Step 2. Enable pages for this document. It SHOULD be a copy by this stage
    auto &pm = doc->getPageManager();
    pm.enablePages();

    bool const trim = standalone && mod->get_param_bool("trimMarks", false);
    bool const bleed_marks = standalone && mod->get_param_bool("bleedMarks", false);
    bool const registration = standalone && mod->get_param_bool("registrationMarks", false);
    bool const colour_bar = standalone && mod->get_param_bool("colourBars", false);
    bool const info = standalone && mod->get_param_bool("pageInformation", false);
    bool const requested_marks = trim || bleed_marks || registration || colour_bar || info;
    if (requested_marks && _area_export) {
        pdf.report.add("(document)",
                       bleed_marks || registration || colour_bar || info
                           ? _("Printer's marks were left out. Choose an artboard to include them.")
                           : _("Trim marks were left out. Choose an artboard to include them."),
                       Severity::Warning);
    }
    bool const printer_marks = requested_marks && !_area_export;
    if (printer_marks) {
        pdf.set_printer_marks(trim, bleed_marks, registration, colour_bar, info ? pm.getPageCount() : 0,
                              mod->get_param_float("trimMarkOffset", PdfBuilder::TrimMarks::OFFSET),
                              mod->get_param_float("trimMarkWeight", PdfBuilder::TrimMarks::WEIGHT));
    }

    uint32_t page = 0;
    // Step 3. Tell the PDF where to draw that whole plate on the PDF pages
    for (auto const &svg_page : pm.getPages()) {
        auto pdf_page = PdfBuilder::PageContext(pdf, svg_page);
        // A CMYK document's transparency is composited in CMYK, as it prints and as
        // Illustrator's pages say.
        if (Colors::DocumentColors::mode(doc) == Colors::Space::Type::CMYK) {
            pdf_page.set_blending_space(CAPY_DEVICE_CS_CMYK);
        }

        auto const bleed = pdf.page_bleed(*svg_page);
        if (printer_marks || (custom_bleed && !_area_export) || !svg_page->isBarePage()) {
            if (PdfBuilder::PageBleed::reduced(bleed, svg_page->getDocumentBleed())) {
                auto const message = custom_bleed
                    ? _("The custom bleed is smaller than the document bleed on at least one side.")
                    : _("This PDF omits the page bleed. To include it, use Marks and Bleeds.");
                pdf.report.add(svg_page->getId() ? svg_page->getId() : svg_page->defaultLabel(),
                               message, Severity::Warning, true);
            }
            pdf_page.set_pagebox(CAPY_BOX_BLEED, bleed);
            pdf_page.set_pagebox(CAPY_BOX_TRIM, svg_page->getDocumentRect());
            pdf_page.set_pagebox(CAPY_BOX_ART, svg_page->getDocumentMargin());
        }

        if (auto label = svg_page->label()) {
            pdf.set_label(page, label);
        }

        if (drawing_id) {
            // The media box no longer ends the artwork at the bleed once there are marks around it.
            pdf_page.paint_drawing(*drawing_id, doc->getRoot()->c2p,
                                   printer_marks ? Geom::OptRect(bleed) : Geom::OptRect());
        }
        if (printer_marks) {
            pdf_page.paint_printer_marks(*svg_page, page + 1);
        }
        // Page links / anchors / annotations are added in post processing.
        pdf_page.add_anchors_for_page(svg_page);
        pdf.add_page(pdf_page);
        page++;
    }
    try {
        pdf.write(compress_content);
        pdf.report.written = true;
    } catch (PdfBuilder::PlacedPagesFailed const &ex) {
        // PROOF: a PDF without the pages placed in it isn't kept: it would print without them.
        g_warning("Couldn't put the placed pages into the PDF: %s", ex.what());
        if (ex.file_written) g_unlink(filename);
        if (staged) pdf.report.error("(document)", ex.what());
        throw Inkscape::Extension::Output::save_failed();
    } catch (PdfBuilder::ThumbnailsFailed const &ex) {
        // PROOF: the update may have been cut short. save() throws this file away.
        pdf.report.error("(document)",
                         Glib::ustring::compose(_("Page thumbnails could not be embedded (%1)."), ex.what()).raw());
        throw Inkscape::Extension::Output::save_failed();
    } catch (std::exception &ex) {
        g_warning("Couldn't save pdf file: %s", ex.what());
        if (staged) pdf.report.error("(document)", ex.what());
        // PROOF: say so. Only warning left the save looking done with no file written.
        throw Inkscape::Extension::Output::save_failed();
    }
}

#include "../clear-n_.h"

void PdfOutput::init()
{
    auto prefs = Preferences::get();
    char const *migrated = "/dialogs/export/pdf/compatibility_migrated";
    if (supports_pdf17() && !prefs->getBool(migrated)) {
        char const *version = "/extensions/org.inkscape.output.pdf.capypdf.PDFversion";
        if (prefs->getString(version) == "PDF-2.0") {
            prefs->setString(version, "PDF-1.7");
        }
        prefs->setBool(migrated, true);
    }

    // clang-format off
    Inkscape::Extension::build_from_mem(
        "<inkscape-extension xmlns=\"" INKSCAPE_EXTENSION_URI "\">\n"
            "<name>Portable Document Format</name>\n"
            "<id>org.inkscape.output.pdf.capypdf</id>\n"
            "<param name=\"PDFversion\" gui-text=\"" N_("Restrict to PDF version:") "\" type=\"optiongroup\" appearance=\"combo\" >\n"
#ifdef PROOF_CAPYPDF_PDF17
                "<option value='PDF-1.7'>" N_("Acrobat 8 (PDF 1.7)") "</option>\n"
#endif
                "<option value='PDF-2.0'>" N_("PDF 2.0") "</option>\n"
            "</param>\n"
            "<param name=\"textToPath\" gui-text=\"" N_("Text output options:") "\" type=\"optiongroup\" appearance=\"radio\">\n"
                "<option value=\"embed\">" N_("Embed fonts") "</option>\n"
                "<option value=\"paths\">" N_("Convert text to paths") "</option>\n"
                "<option value=\"LaTeX\">" N_("Omit text in PDF and create LaTeX file") "</option>\n"
            "</param>\n"
            "<param name='strokesToPath' gui-text='" N_("Convert strokes to outlines") "' type='bool'>false</param>\n"
#ifdef PROOF_CAPYPDF_PDF17
            "<param name='compressContent' gui-text='" N_("Compress text and line art") "' type='bool'>true</param>\n"
            "<param name='predictRgbImages' gui-text='" N_("Optimize RGB pictures without losing detail") "' type='bool'>false</param>\n"
            "<param name='monoPng1Bit' gui-text='" N_("Keep monochrome PNGs at 1 bit") "' type='bool'>false</param>\n"
            "<param name='keepRetainedGrayIcc' gui-text='" N_("Include retained grayscale ICC profiles") "' type='bool'>false</param>\n"
            "<param name='downsampleRgb' gui-text='" N_("Bicubic downsampling for RGB PNG pictures") "' type='optiongroup' appearance='combo'>\n"
                "<option value='off'>" N_("Off") "</option>\n"
                "<option value='300'>" N_("300 ppi for pictures above 450 ppi") "</option>\n"
                "<option value='150'>" N_("150 ppi for pictures above 225 ppi") "</option>\n"
                "<option value='96'>" N_("96 ppi for pictures above 144 ppi") "</option>\n"
            "</param>\n"
            "<param name='downsampleGray' gui-text='" N_("Bicubic downsampling for grayscale PNG pictures") "' type='optiongroup' appearance='combo'>\n"
                "<option value='off'>" N_("Off") "</option>\n"
                "<option value='300'>" N_("300 ppi for pictures above 450 ppi") "</option>\n"
                "<option value='150'>" N_("150 ppi for pictures above 225 ppi") "</option>\n"
                "<option value='96'>" N_("96 ppi for pictures above 144 ppi") "</option>\n"
            "</param>\n"
#ifdef HAVE_JPEG
            "<param name='jpegRgb' gui-text='" N_("JPEG quality for RGB PNG pictures") "' type='optiongroup' appearance='combo'>\n"
                "<option value='off'>" N_("Off") "</option>\n"
                "<option value='95'>" N_("High (95)") "</option>\n"
                "<option value='80'>" N_("Medium (80)") "</option>\n"
                "<option value='60'>" N_("Low (60)") "</option>\n"
            "</param>\n"
            "<param name='jpegGray' gui-text='" N_("JPEG quality for grayscale PNG pictures") "' type='optiongroup' appearance='combo'>\n"
                "<option value='off'>" N_("Off") "</option>\n"
                "<option value='95'>" N_("High (95)") "</option>\n"
                "<option value='80'>" N_("Medium (80)") "</option>\n"
                "<option value='60'>" N_("Low (60)") "</option>\n"
            "</param>\n"
#endif
#endif
            "<param name='usePageBleed' gui-text='" N_("Include document bleed") "' type='bool'>true</param>\n"
            "<param name='bleedTop' gui-text='" N_("Top bleed (pt)") "' type='float' min='0' max='1440' precision='2'>0</param>\n"
            "<param name='bleedRight' gui-text='" N_("Right bleed (pt)") "' type='float' min='0' max='1440' precision='2'>0</param>\n"
            "<param name='bleedBottom' gui-text='" N_("Bottom bleed (pt)") "' type='float' min='0' max='1440' precision='2'>0</param>\n"
            "<param name='bleedLeft' gui-text='" N_("Left bleed (pt)") "' type='float' min='0' max='1440' precision='2'>0</param>\n"
            "<param name='trimMarks' gui-text='" N_("Trim marks") "' type='bool'>false</param>\n"
            "<param name='bleedMarks' gui-text='" N_("Bleed marks") "' type='bool'>false</param>\n"
            "<param name='trimMarkOffset' gui-text='" N_("Trim mark offset (pt)") "' type='float' min='0' max='144' precision='2'>6</param>\n"
            "<param name='trimMarkWeight' gui-text='" N_("Trim and bleed mark weight (pt)") "' type='float' min='0.1' max='2' precision='2'>0.25</param>\n"
            "<param name='registrationMarks' gui-text='" N_("Registration marks") "' type='bool'>false</param>\n"
            "<param name='colourBars' gui-text='" N_("CMYK colour bar") "' type='bool'>false</param>\n"
            "<param name='pageInformation' gui-text='" N_("Page information") "' type='bool'>false</param>\n"
            "<param name='preserveHyperlinks' gui-text='" N_("Preserve hyperlinks") "' type='bool'>true</param>\n"
            "<param name='preserveLayers' gui-text='" N_("Preserve visible layers") "' type='bool'>true</param>\n"
            "<param name='fastWebView' gui-text='" N_("Optimize for Fast Web View") "' type='bool'>false</param>\n"
#if defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
            "<param name='embedThumbnails' gui-text='" N_("Embed page thumbnails") "' type='bool'>false</param>\n"
#endif
            "<param name=\"blurToBitmap\" gui-text=\"" N_("Rasterize filter effects") "\" type=\"bool\">true</param>\n"
            "<param name=\"resolution\" gui-text=\"" N_("Resolution for rasterization (dpi):") "\" type=\"int\" min=\"1\" max=\"10000\">300</param>\n"
            "<output is_exported='true' priority='4'>\n"
                "<extension>.pdf</extension>\n"
                "<mimetype>application/pdf</mimetype>\n"
                "<filetypename>PDF (*.pdf)</filetypename>\n"
                "<filetypetooltip>PDF File</filetypetooltip>\n"
            "</output>\n"
        "</inkscape-extension>", std::make_unique<PdfOutput>());
    // clang-format on
}

} // namespace Inkscape::Extension::Internal
