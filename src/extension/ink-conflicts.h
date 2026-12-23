// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_INK_CONFLICTS_H
#define INKSCAPE_EXTENSION_INK_CONFLICTS_H

#include "colors/ink/ink-table.h"
#include "extension/export-report.h"
#include <glibmm/ustring.h>

namespace Inkscape::Extension {

// Ordinary PDF retains its existing plate choices. An already refused native
// write can also identify the carriers, even though its PDF page is never made.
inline void report_ink_conflicts(ExportReport &report, SPDocument const &doc)
{
    auto const inks = Ink::InkTable::build(doc);
    for (auto const &conflict : inks->conflicts()) {
        std::string carriers;
        for (auto const &def : conflict.seen) {
            if (!carriers.empty()) carriers += ", ";
            carriers += def.carrier;
        }
        report.add(std::move(carriers), Glib::ustring::compose(
            _("Ink “%1” has conflicting full-strength definitions."), inks->inks()[conflict.ink].name).raw(),
            Severity::Warning);
    }
}

} // namespace Inkscape::Extension
#endif
