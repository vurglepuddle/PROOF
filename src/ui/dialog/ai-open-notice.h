// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <glibmm/i18n.h>
#include <glibmm/ustring.h>

#include "extension/internal/pdfinput/ai-offboard.h"

namespace Inkscape::UI::Dialog {

/// Compose one plain-text canvas notice so warnings cannot replace one another.
inline Glib::ustring ai_open_notice(Extension::Internal::AiNative::VariableLibrary const &library,
                                    Extension::Internal::AiNative::AppearanceNotice const &appearance,
                                    bool offboard)
{
    Glib::ustring notice;
    auto append = [&](Glib::ustring const &line) {
        if (!notice.empty()) notice += "\n";
        notice += line;
    };
    if (library.needs_notice()) {
        if (library.incomplete) {
            append(_("PROOF could not read the Illustrator variable library."));
        } else {
            auto const variables = Glib::ustring::compose(
                ngettext("%1 variable", "%1 variables", library.variables), library.variables);
            auto const data = Glib::ustring::compose(
                ngettext("%1 data set", "%1 data sets", library.data_sets), library.data_sets);
            append(Glib::ustring::compose(_("PROOF did not import %1 and %2."), variables, data));
        }
    }
    if (auto const n = appearance.named_styles) {
        append(Glib::ustring::compose(
            ngettext("%1 path kept its fill and stroke without its named style link.",
                     "%1 paths kept their fills and strokes without their named style links.", n), n));
    }
    if (auto const n = appearance.unused_stops) {
        append(Glib::ustring::compose(
            ngettext("At 100%% PROOF kept Illustrator’s first color and omitted %1 unused gradient stop.",
                     "At 100%% PROOF kept Illustrator’s first color and omitted %1 unused gradient stops.", n), n));
        Glib::ustring label = appearance.first_gradient;
        if (!label.empty() && label.validate() &&
            std::all_of(label.begin(), label.end(), [](gunichar c) { return g_unichar_isprint(c); })) {
            if (label.size() > 35) label = label.substr(0, 34) + "…";
            append(Glib::ustring::compose(_("Check gradient “%1”."), label));
        }
    }
    if (!notice.empty()) append(_("Save a copy to keep the original file and its data."));
    if (offboard) {
        if (!notice.empty()) notice += "\n";
        append(_("The PDF check didn't cover artwork outside the artboards.\n"
                 "Use Zoom Drawing to review it before printing."));
    }
    return notice;
}

} // namespace Inkscape::UI::Dialog
