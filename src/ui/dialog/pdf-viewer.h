// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PDF_VIEWER_H
#define INKSCAPE_UI_DIALOG_PDF_VIEWER_H

#include <string>

namespace Inkscape::UI::Dialog {

/// Native filename chosen for this save. The file might not exist yet.
bool local_pdf_destination(std::string const &path);

/// Check the published file before offering Open PDF and again on activation.
bool can_view_pdf(std::string const &path);
bool view_pdf(std::string const &path);

} // namespace Inkscape::UI::Dialog
#endif
