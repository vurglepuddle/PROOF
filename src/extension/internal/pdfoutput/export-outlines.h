// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_PDF_EXPORT_OUTLINES_H
#define INKSCAPE_EXTENSION_PDF_EXPORT_OUTLINES_H

#include <string_view>
#include "extension/export-report.h"

class SPDocument;
namespace Inkscape::Text { class Layout; }

namespace Inkscape::Extension::Internal::PdfBuilder {

bool is_cut_name(std::string_view name);
void check_text_opacity(Text::Layout const &layout, std::string const &id, ExportReport &report);
void report_missing_path_decoration(std::string const &id, ExportReport &report);
void check_path_decoration_gaps(Text::Layout const &layout, std::string const &id, ExportReport &report);
void outline_for_export(SPDocument *document, bool text, bool strokes, ExportReport *report = nullptr);

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif
