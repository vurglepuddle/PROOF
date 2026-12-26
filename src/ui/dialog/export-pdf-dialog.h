// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_UI_DIALOG_EXPORT_PDF_DIALOG_H
#define SEEN_UI_DIALOG_EXPORT_PDF_DIALOG_H

#include <string>

namespace Inkscape::Extension { class Output; }

namespace Inkscape::UI::Dialog {

struct PdfExportSettings
{
    std::string version = "PDF-1.7";
    std::string text = "embed";
    bool strokes = false;
    bool rasterize = true;
    int resolution = 300;
    bool page_bleed = true;
    bool trim_marks = false;
    double trim_mark_offset = 6; ///< In points, like the weight. The registration marks keep it too.
    double trim_mark_weight = 0.25;
    bool registration_marks = false;
    bool hyperlinks = true;

    static PdfExportSettings load(Extension::Output const &output);
    void apply(Extension::Output &output) const;
    bool has_warnings() const { return version == "PDF-2.0" || text != "embed" || strokes || !page_bleed; }
};

bool export_pdf_dialog(Extension::Output &output, bool settings);

} // namespace Inkscape::UI::Dialog

#endif
