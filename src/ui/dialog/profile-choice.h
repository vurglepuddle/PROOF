// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PROFILE_CHOICE_H
#define INKSCAPE_UI_DIALOG_PROFILE_CHOICE_H

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glibmm/i18n.h>
#include <glibmm/miscutils.h>
#include <gtkmm/comboboxtext.h>

#include "colors/cms/profile.h"
#include "preferences.h"

namespace Inkscape::UI::Dialog {

enum class ProfileChoice { Monitor, Proof };

/// Populate once from the profiles already discovered by CMS::System.
/// Only the exact file ID identifies a choice. Descriptions can repeat.
inline void init_profile_choice(Gtk::ComboBoxText &combo,
                                std::vector<std::shared_ptr<Colors::CMS::Profile>> const &profiles,
                                ProfileChoice role)
{
    bool const monitor = role == ProfileChoice::Monitor;
    auto const key = monitor ? "/options/displayprofile/uri" : "/options/softproof/uri";
    auto const current = Preferences::get()->getString(key);
    if (monitor) combo.append(_("<none>"));

    // Keep duplicate descriptions in a stable order and collapse repeated
    // discoveries of the same file. Never expose the parent directory.
    std::map<std::string, std::map<std::string, bool>> choices;
    for (auto const &profile : profiles) {
        if (!profile || profile->getPath().empty() ||
            !g_utf8_validate(profile->getPath().c_str(), -1, nullptr)) continue;
        choices[profile->getName()].emplace(profile->getPath(), profile->inHome());
    }
    for (auto const &[name, paths] : choices) {
        unsigned index = 0;
        for (auto const &[path, user] : paths) {
            Glib::ustring label = name.empty() ? _("Unnamed profile") : name;
            if (paths.size() > 1) {
                // TRANSLATORS: profile description, filename, location, ordinal, count.
                label = Glib::ustring::compose(_("%1 (%2, %3, %4 of %5)"), label, Glib::path_get_basename(path),
                                               user ? _("User") : _("System"), ++index, paths.size());
            }
            combo.append(path, label);
        }
    }

    // A missing file leaves the list unselected and the preference intact.
    // Connect only after restoring selection so opening Preferences is read-only.
    if (current.empty()) {
        combo.set_active(monitor ? 0 : -1);
    } else if (!combo.set_active_id(current)) {
        combo.set_active(-1);
    }
    combo.signal_changed().connect([&combo, key, monitor] {
        auto const row = combo.get_active_row_number();
        if (row < 0) return;
        auto const id = combo.get_active_id();
        if (!id.empty() || (monitor && row == 0)) Preferences::get()->setString(key, id);
    });
}

} // namespace Inkscape::UI::Dialog

#endif
