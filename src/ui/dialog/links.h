// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_LINKS_H
#define INKSCAPE_UI_DIALOG_LINKS_H

#include <functional>
#include <string>
#include <vector>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/scrolledwindow.h>
#include <sigc++/scoped_connection.h>

#include "dialog-base.h"

class SPImage;

namespace Inkscape::UI::Dialog {

/// A row per linked picture, including independent placements of the same file.
class LinksPanel final : public DialogBase
{
public:
    using PickFile = std::function<std::string(Gtk::Window *, Glib::ustring const &)>;
    explicit LinksPanel(PickFile pick = {});
    ~LinksPanel() override;
    void update() override;

private:
    struct Entry;
    void documentReplaced() override;
    void selectionChanged(Selection *selection) override;
    void schedule();
    void rebuild(std::vector<SPImage *> const &pictures, SPImage *keep);
    void filter(SPImage *keep);
    void describe();
    void locate();
    void relink();
    SPImage *selected(bool current = true) const;

    PickFile _pick;
    Gtk::Label _summary;
    Gtk::CheckButton _missing;
    Gtk::ScrolledWindow _scroll;
    Gtk::ListBox _list;
    Gtk::Label _detail;
    Gtk::Box _actions{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Button _go, _relink;
    std::vector<Entry> _entries;
    unsigned _generation = 0;
    bool _unreadable = false;
    sigc::scoped_connection _modified, _committed, _pending;
};

} // namespace Inkscape::UI::Dialog

#endif
