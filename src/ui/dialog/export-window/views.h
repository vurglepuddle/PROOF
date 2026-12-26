// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXPORT_WINDOW_VIEWS_H
#define INKSCAPE_EXPORT_WINDOW_VIEWS_H

#include "state.h"
#include <gtkmm/box.h>
#include <gtkmm/gridview.h>
#include <gtkmm/listview.h>
#include <gtkmm/label.h>
#include <gtkmm/stringlist.h>
#include <gtkmm/scrolledwindow.h>

namespace Inkscape::UI::Dialog::ExportPlanning {

void accessible(Gtk::Widget &widget, Glib::ustring const &text);
void truncate(Gtk::Label &label);

class ExportTileGrid : public Gtk::ScrolledWindow {
public:
    ExportTileGrid();
    ~ExportTileGrid() override;
    void refresh(ExportTileModel const &model, double dpi, ExportThumbnails::Render render);
    void set_background(uint32_t rgba);
    void ticks();
    void detach();
    ExportThumbnails thumbnails;
    std::function<void(unsigned, bool)> tick;
    std::function<void(std::string)> focus_note;
private:
    class Card;
    bool draw_one();
    void bind(Card &card, unsigned i);
    Gtk::GridView _grid;
    Glib::RefPtr<Gtk::StringList> _list = Gtk::StringList::create();
    std::map<unsigned, Card *> _bound;
    ExportTileModel const *_model = nullptr;
    ExportThumbnails::Render _render;
    sigc::scoped_connection _idle, _columns, _align;
    double _dpi = 96;
    uint32_t _background = 0xffffff00;
    unsigned _next = 0;
};

class ExportFileList : public Gtk::Box {
public:
    ExportFileList();
    ~ExportFileList() override;
    std::function<void(std::string)> focus_note;
    void refresh(Plan const &plan, std::vector<Result> const *results = nullptr);
private:
    struct Line {
        std::string name, size, state, detail;
        bool alert;
        bool operator==(Line const &) const = default;
    };
    void range();
    Gtk::Box _header;
    Gtk::Label _title, _range;
    Gtk::ScrolledWindow _scroll;
    Gtk::ListView _view;
    Glib::RefPtr<Gtk::StringList> _list = Gtk::StringList::create();
    std::vector<Line> _lines;
    sigc::scoped_connection _scrolled, _resized;
};

} // namespace Inkscape::UI::Dialog::ExportPlanning
#endif
