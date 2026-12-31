// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_UI_DIALOG_PDF_JOB_OPTIONS_DIALOG_H
#define SEEN_UI_DIALOG_PDF_JOB_OPTIONS_DIALOG_H

#include "pdf-job-options.h"
#include <glibmm/refptr.h>
#include <optional>

namespace Gio { class File; }
namespace Gtk { class Window; }

namespace Inkscape::UI::Dialog::JobOptions {

/// Check the name and local path without opening a file. The reader also checks type and size.
bool local_settings_path(Gio::File const &file);

/// Read one selected local file. No preferences or drawing state are changed.
Preview read_file(Gio::File &file, PdfExportSettings const &current, Capabilities available);

/// Review a dropped file or ask for one. Only explicit acceptance returns a draft.
std::optional<PdfExportSettings> choose(Gtk::Window &parent, PdfExportSettings const &current, Capabilities available,
                                        Glib::RefPtr<Gio::File> file = {});
bool review(Gtk::Window &parent, Preview const &draft);

} // namespace Inkscape::UI::Dialog::JobOptions

#endif
