// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PRESET_NAME_H
#define INKSCAPE_UI_DIALOG_PRESET_NAME_H

#include <iterator>
#include <string>
#include <glibmm/ustring.h>

namespace Inkscape::UI::Dialog::PresetName {

inline Glib::ustring trimmed(Glib::ustring const &text)
{
    auto begin = text.begin(), end = text.end();
    while (begin != end && g_unichar_isspace(*begin)) ++begin;
    while (end != begin && g_unichar_isspace(*std::prev(end))) --end;
    return Glib::ustring(begin, end);
}

/// The same for names that look the same or differ only in case, and empty for one that shows nothing.
inline std::string name_key(Glib::ustring const &name)
{
    if (!name.validate()) return {}; // GLib gives no text back for it.
    Glib::ustring key;
    bool space = false;
    for (gunichar c : name.normalize(Glib::NormalizeMode::NFKC).casefold()) {
        if (g_unichar_type(c) == G_UNICODE_FORMAT) continue;
        if (g_unichar_isspace(c)) {
            space = !key.empty();
        } else {
            if (space) key += ' ';
            key += c;
            space = false;
        }
    }
    return key.raw();
}

} // namespace Inkscape::UI::Dialog::PresetName
#endif
