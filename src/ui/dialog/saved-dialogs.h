// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_SAVED_DIALOGS_H
#define INKSCAPE_UI_SAVED_DIALOGS_H

#include <algorithm>
#include <glibmm/keyfile.h>
#include <vector>

namespace Inkscape::UI::Dialog {

// Export used to be a tab. Ignore it before creating its floating window,
// column or notebook. Keep the old tab numbers in the user's layout file.
struct SavedDialogs {
    std::vector<Glib::ustring> tabs;
    int active = -1;

    SavedDialogs(std::vector<Glib::ustring> const &names, int selected = -1)
    {
        for (int i = 0; i < int(names.size()); ++i) {
            if (i == selected) active = int(tabs.size());
            if (names[i] != "Export") tabs.push_back(names[i]);
        }
        active = std::min(active, int(tabs.size()) - 1);
    }

    static bool has_column(Glib::KeyFile const &file, Glib::ustring const &column)
    {
        try {
            auto count = file.get_integer(column, "NotebookCount");
            for (int i = 0; i < count; ++i) {
                auto key = Glib::ustring::compose("Notebook%1Dialogs", i);
                if (!SavedDialogs(file.get_string_list(column, key)).tabs.empty()) return true;
            }
        } catch (Glib::Error const &) {
            return true; // Leave malformed layouts to the normal reader and its diagnostics.
        }
        return false;
    }

    static bool has_window(Glib::KeyFile const &file, Glib::ustring const &window)
    {
        try {
            auto count = file.get_integer(window, "ColumnCount");
            for (int i = 0; i < count; ++i) {
                if (has_column(file, window + "Column" + std::to_string(i))) return true;
            }
        } catch (Glib::Error const &) {
            return true;
        }
        return false;
    }
};

} // namespace Inkscape::UI::Dialog
#endif
