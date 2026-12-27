// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_UI_DIALOG_PDF_JOB_OPTIONS_H
#define SEEN_UI_DIALOG_PDF_JOB_OPTIONS_H

#include "export-pdf-dialog.h"
#include <string_view>

namespace Inkscape::UI::Dialog::JobOptions {

struct Capabilities {
    bool pdf17;
    bool thumbnails;
    bool web;
    bool compression;
    bool bars;
    bool info;
    bool downsample_rgb = false;
    bool jpeg_rgb = false;
    bool bleed_marks = false;
    bool downsample_gray = false;
    bool jpeg_gray = false;
};

struct Preview {
    PdfExportSettings settings;
    std::vector<Glib::ustring> choices;
    std::vector<Glib::ustring> warnings;
    std::size_t skipped = 0;
    Glib::ustring error;
    bool can_apply() const { return error.empty() && !choices.empty(); }
};

/// Copy explicit settings onto a draft without changing the writer, a preset or the document.
Preview preview(std::string_view bytes, PdfExportSettings const &current, Capabilities available);

} // namespace Inkscape::UI::Dialog::JobOptions

#endif
