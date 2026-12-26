// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXPORT_WINDOW_FORMATS_H
#define INKSCAPE_EXPORT_WINDOW_FORMATS_H

#include "state.h"
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/label.h>
#include <gtkmm/scrolledwindow.h>

namespace Inkscape::UI::Dialog::ExportPlanning {

Extension::Output *lookup(std::string const &id);

class ExportFormatRows : public Gtk::Box {
public:
    ExportFormatRows();
    ~ExportFormatRows() override;
    void reset(std::vector<Recipe> rows);
    std::vector<Recipe> recipes() const;
    void describe(Plan const &plan, Mode mode);
    void hint(double dpi, double base_dpi);
    void add();
    void defaults_action(bool restore, bool available);
    Gtk::Button defaults;
    std::function<void()> changed;
    std::function<SPDocument *()> document;
private:
    class Line;
    void append_row(Recipe recipe);
    void remove_row(Line *line);
    void renumber();
    Gtk::Box _header{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::ScrolledWindow _scroll;
    Gtk::Box _list{Gtk::Orientation::VERTICAL, 10};
    Gtk::Box _actions{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Label _defaults_label;
    Gtk::Button _add;
    std::vector<std::unique_ptr<Line>> _rows;
};

} // namespace Inkscape::UI::Dialog::ExportPlanning
#endif
