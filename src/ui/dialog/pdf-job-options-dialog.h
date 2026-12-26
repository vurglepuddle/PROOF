// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_UI_DIALOG_PDF_JOB_OPTIONS_DIALOG_H
#define SEEN_UI_DIALOG_PDF_JOB_OPTIONS_DIALOG_H

#include "pdf-job-options.h"
#include <optional>

namespace Gio { class File; }
namespace Gtk { class Window; }

namespace Inkscape::UI::Dialog::JobOptions {

/// Read one selected local file. No preferences or drawing state are changed.
Preview read_file(Gio::File &file, PdfExportSettings const &current, Capabilities available);

/// Return a draft only when the user explicitly accepts the listed settings.
std::optional<PdfExportSettings> choose(Gtk::Window &parent, PdfExportSettings const &current, Capabilities available);
bool review(Gtk::Window &parent, Preview const &draft);

} // namespace Inkscape::UI::Dialog::JobOptions

#endif
