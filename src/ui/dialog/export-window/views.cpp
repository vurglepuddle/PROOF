// SPDX-License-Identifier: GPL-2.0-or-later
#include "views.h"
#include "colors/utils.h"
#include "display/cairo-utils.h"

#include <gtkmm/checkbutton.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/listitem.h>
#include <gtkmm/noselection.h>
#include <gtkmm/signallistitemfactory.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/adjustment.h>
#include <glibmm/main.h>
#include <glibmm/i18n.h>
#include <cmath>

namespace Inkscape::UI::Dialog::ExportPlanning {

void accessible(Gtk::Widget &widget, Glib::ustring const &text)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, text.c_str(), -1);
}

void truncate(Gtk::Label &label)
{
    label.set_xalign(0);
    label.set_ellipsize(Pango::EllipsizeMode::MIDDLE);
    label.set_max_width_chars(1);
    label.set_hexpand(true);
}

namespace {
std::string dimensions(int width, int height)
{
    return std::to_string(width) + " × " + std::to_string(height);
}

class FileLine : public Gtk::Box {
public:
    FileLine() : Gtk::Box(Gtk::Orientation::HORIZONTAL, 6)
    {
        add_css_class("file-line");
        truncate(name);
        size.set_size_request(108, -1);
        size.set_ellipsize(Pango::EllipsizeMode::END);
        size.set_max_width_chars(1);
        size.set_xalign(1);
        state.set_size_request(86, -1);
        state.set_xalign(0);
        append(name);
        append(size);
        append(state);
    }
    Gtk::Label name, size, state;
};
}

class ExportTileGrid::Card : public Gtk::ToggleButton {
public:
    explicit Card(ExportTileGrid &owner) : _owner(owner)
    {
        add_css_class("export-card");
        set_halign(Gtk::Align::START);
        set_valign(Gtk::Align::CENTER);
        set_size_request(172, 214);
        _picture.set_content_width(150);
        _picture.add_css_class("export-picture");
        _picture.set_content_height(124);
        _picture.set_draw_func(sigc::mem_fun(*this, &Card::paint));
        _body.append(_picture);
        _body.append(_caption);
        _caption.append(_check);
        _check.set_can_target(false);
        _check.set_focusable(false);
        _caption.append(_name);
        truncate(_name);
        _name.add_css_class("tile-title");
        _body.append(_size);
        _size.set_xalign(0);
        _size.add_css_class("note");
        _body.append(_missing);
        _missing.set_xalign(0);
        _missing.add_css_class("alert");
        set_child(_body);

        auto click = Gtk::GestureClick::create();
        click->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        click->signal_pressed().connect([this, g = click.get()](int, double, double) {
            _shift = bool(g->get_current_event_state() & Gdk::ModifierType::SHIFT_MASK);
        });
        add_controller(click);
        signal_clicked().connect([this] {
            if (_owner.tick) _owner.tick(index, _shift);
            _shift = false;
        });
        auto keys = Gtk::EventControllerKey::create();
        keys->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        keys->signal_key_pressed().connect(sigc::mem_fun(*this, &Card::key), false);
        add_controller(keys);
        auto focus = Gtk::EventControllerFocus::create();
        focus->signal_enter().connect([this] {
            if (_owner.focus_note) _owner.focus_note(_full);
        });
        focus->signal_leave().connect([this] {
            if (_owner.focus_note) _owner.focus_note({});
        });
        add_controller(focus);
    }

    void update(Tile const &tile)
    {
        auto const &c = tile.item;
        auto px = [&](double length) {
            return int(std::clamp(std::round(length * _owner._dpi / 96), 1., double(INT_MAX)));
        };
        auto size = dimensions(px(c.area.width()), px(c.area.height())) + " px";
        _full = std::to_string(index + 1) + ". " + c.label;
        _name.set_text(_full);
        set_tooltip_text(_full);
        _missing.set_text(tile.missing ? _("! Missing picture") : "");
        _size.set_text(size);
        _size.set_ellipsize(Pango::EllipsizeMode::MIDDLE);
        _size.set_max_width_chars(1);
        auto what = _owner._model->mode() == Mode::Pages ? _("Artboard") :
                    _owner._model->mode() == Mode::Layers ? _("Layer") : _("Item");
        _description = Glib::ustring::compose(_("%1, %2 %3 of %4, %5 %6"), c.label, what, index + 1,
                                             _owner._model->tiles().size(), size, _missing.get_text());
        _announced.reset();
        check(tile.checked);
    }

    void check(bool on)
    {
        if (_announced == on && get_active() == on) return;
        _announced = on;
        if (get_active() != on) set_active(on);
        _check.set_active(on);
        accessible(*this, _description + (on ? _(", ticked") : _(", not ticked")));
    }

    void image(Surface const &surface)
    {
        if (_surface == surface) return;
        _surface = surface;
        _picture.queue_draw();
    }

    void redraw() { _picture.queue_draw(); }

    unsigned index = 0;
private:
    bool key(guint keyval, guint, Gdk::ModifierType mods)
    {
        if (!_owner._model) return false;
        auto count = int(_owner._model->tiles().size());
        auto columns = std::max(1, _owner._grid.get_width() / 186);
        auto rows = std::max(1, _owner.get_height() / 228);
        Move move;
        bool shift = bool(mods & Gdk::ModifierType::SHIFT_MASK);
        switch (keyval) {
            case GDK_KEY_space:
                _owner.tick(index, shift);
                return true;
            case GDK_KEY_Left: move = Move::Left; break;
            case GDK_KEY_Right: move = Move::Right; break;
            case GDK_KEY_Up: move = Move::Up; break;
            case GDK_KEY_Down: move = Move::Down; break;
            case GDK_KEY_Home: move = Move::Home; break;
            case GDK_KEY_End: move = Move::End; break;
            case GDK_KEY_Page_Up: move = Move::PageUp; break;
            case GDK_KEY_Page_Down: move = Move::PageDown; break;
            default: return false;
        }
        if (!count) return false;
        auto pos = move_focus(index, count, columns, rows, move);
        if (shift) _owner.tick(pos, true);
        _owner._grid.scroll_to(pos, Gtk::ListScrollFlags::FOCUS);
        if (_owner._bound.contains(pos)) _owner._bound.at(pos)->grab_focus();
        return true;
    }

    void paint(Cairo::RefPtr<Cairo::Context> const &cr, int w, int h)
    {
        if (!_surface) return;
        auto width = _surface->get_width();
        auto height = _surface->get_height();
        auto s = std::min((w - 8.) / width, (h - 8.) / height);
        if (s <= 0) return;
        double x = std::floor((w - width * s) / 2);
        double y = std::floor((h - height * s) / 2);
        cr->save();
        cr->translate(x, y);
        // Paint inside the export area only. The cached art stays transparent,
        // so even a drag in the colour picker never redraws the document.
        cr->rectangle(0, 0, width * s, height * s);
        cr->clip();
        auto bg = _owner._background;
        if (SP_RGBA32_A_F(bg) < 1) {
            cr->set_source(ink_cairo_pattern_create_checkerboard(0xffffff00, false));
            cr->paint();
        }
        cr->set_source_rgba(SP_RGBA32_R_F(bg), SP_RGBA32_G_F(bg), SP_RGBA32_B_F(bg), SP_RGBA32_A_F(bg));
        cr->paint();
        cr->scale(s, s);
        cr->set_source(_surface, 0, 0);
        cr->paint();
        cr->restore();
        cr->set_source_rgb(.5, .5, .5);
        cr->set_line_width(1);
        cr->rectangle(x - .5, y - .5, std::ceil(width * s) + 1, std::ceil(height * s) + 1);
        cr->stroke();
    }

    ExportTileGrid &_owner;
    Gtk::Box _body{Gtk::Orientation::VERTICAL, 3};
    Gtk::Box _caption{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::DrawingArea _picture;
    Gtk::CheckButton _check;
    Gtk::Label _name, _size, _missing;
    Surface _surface;
    std::string _full;
    Glib::ustring _description;
    std::optional<bool> _announced;
    bool _shift = false;
};

ExportTileGrid::ExportTileGrid()
{
    set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    set_vexpand(true);
    set_child(_grid);
    _grid.add_css_class("tile-grid");
    _grid.set_min_columns(1);
    _grid.set_max_columns(12);
    // GridView divides all spare width between cells. Reserve the partial
    // column on the right so both axes keep the same 14 px gap.
    auto horizontal = get_hadjustment();
    _columns = horizontal->signal_changed().connect([this] {
        auto width = get_width();
        if (width < 186) return;
        auto margin = width - std::min(12, width / 186) * 186;
        _align = Glib::signal_idle().connect([this, margin] {
            if (_grid.get_margin_end() != margin) _grid.set_margin_end(margin);
            return false;
        });
    });
    _grid.set_model(Gtk::NoSelection::create(_list));
    auto factory = Gtk::SignalListItemFactory::create();
    factory->signal_setup().connect([this](auto const &item) {
        item->set_activatable(false);
        item->set_focusable(false);
        item->set_child(*Gtk::make_managed<Card>(*this));
    });
    factory->signal_bind().connect([this](auto const &item) {
        bind(*static_cast<Card *>(item->get_child()), item->get_position());
    });
    factory->signal_unbind().connect([this](auto const &item) {
        auto card = static_cast<Card *>(item->get_child());
        if (auto it = _bound.find(card->index); it != _bound.end() && it->second == card) _bound.erase(it);
        card->image({});
    });
    _grid.set_factory(factory);
}

ExportTileGrid::~ExportTileGrid()
{
    _columns.disconnect();
    detach();
    _grid.set_factory({});
}

void ExportTileGrid::detach()
{
    _idle.disconnect();
    _list->splice(0, _list->get_n_items(), {});
    _model = nullptr;
    _render = {};
    thumbnails.clear();
}

void ExportTileGrid::bind(Card &card, unsigned i)
{
    if (!_model || i >= _model->tiles().size()) return;
    card.index = i;
    _bound[i] = &card;
    auto const &tile = _model->tiles()[i];
    card.update(tile);
    card.image(thumbnails.needs(tile) ? Surface{} : thumbnails.get(tile, _render));
}

void ExportTileGrid::refresh(ExportTileModel const &model, double dpi, ExportThumbnails::Render render)
{
    _dpi = dpi;
    _render = std::move(render);
    _model = &model;
    auto n = _list->get_n_items();
    if (n != model.tiles().size()) _list->splice(0, n, std::vector<Glib::ustring>(model.tiles().size(), ""));
    for (auto [i, card] : _bound) bind(*card, i);
    _next = 0;
    _idle = Glib::signal_idle().connect(sigc::mem_fun(*this, &ExportTileGrid::draw_one));
}

void ExportTileGrid::set_background(uint32_t rgba)
{
    if (_background == rgba) return;
    _background = rgba;
    for (auto const &[i, card] : _bound) card->redraw();
}

void ExportTileGrid::ticks()
{
    for (auto [i, card] : _bound) {
        if (i < _model->tiles().size()) card->check(_model->tiles()[i].checked);
    }
}

bool ExportTileGrid::draw_one()
{
    if (!_model) return false;
    auto const &tiles = _model->tiles();
    // Only one render per idle. A newly scrolled-in tile jumps the queue.
    for (auto [i, card] : _bound) {
        if (i < tiles.size() && card->get_mapped() && thumbnails.needs(tiles[i])) {
            card->image(thumbnails.get(tiles[i], _render));
            return true;
        }
    }
    while (_next < tiles.size()) {
        auto i = _next++;
        if (!thumbnails.needs(tiles[i])) continue;
        auto image = thumbnails.get(tiles[i], _render);
        if (_bound.contains(i)) _bound.at(i)->image(image);
        return true;
    }
    return false;
}

ExportFileList::ExportFileList() : Gtk::Box(Gtk::Orientation::VERTICAL, 6)
{
    _header.append(_title);
    _title.set_hexpand(true);
    _title.set_xalign(0);
    _header.append(_range);
    _range.add_css_class("note");
    append(_header);
    append(_scroll);
    _scroll.set_size_request(-1, 166);
    _scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::ALWAYS);
    _scroll.set_overlay_scrolling(false);
    _scroll.set_child(_view);
    _view.set_model(Gtk::NoSelection::create(_list));
    _view.add_css_class("export-files");
    auto factory = Gtk::SignalListItemFactory::create();
    factory->signal_setup().connect([this](auto const &item) {
        auto line = Gtk::make_managed<FileLine>();
        item->set_child(*line);
        item->set_focusable(false);
        line->set_focusable(true);
        auto focus = Gtk::EventControllerFocus::create();
        focus->signal_enter().connect([this, line] {
            if (focus_note) focus_note(line->name.get_text());
        });
        focus->signal_leave().connect([this] {
            if (focus_note) focus_note({});
        });
        line->add_controller(focus);
    });
    factory->signal_bind().connect([this](auto const &item) {
        auto line = static_cast<FileLine *>(item->get_child());
        auto const &data = _lines.at(item->get_position());
        line->name.set_text(data.name);
        line->size.set_text(data.size);
        line->state.set_text(data.state);
        if (data.alert) line->state.add_css_class("alert");
        else line->state.remove_css_class("alert");
        line->set_tooltip_text(data.detail);
        accessible(*line, data.detail);
    });
    _view.set_factory(factory);
    auto adj = _scroll.get_vadjustment();
    _scrolled = adj->signal_value_changed().connect(sigc::mem_fun(*this, &ExportFileList::range));
    _resized = adj->signal_changed().connect(sigc::mem_fun(*this, &ExportFileList::range));
}

ExportFileList::~ExportFileList()
{
    _scrolled.disconnect();
    _resized.disconnect();
    _view.set_factory({});
}

void ExportFileList::range()
{
    auto adj = _scroll.get_vadjustment();
    auto count = _lines.size();
    auto first = int(adj->get_value() / 32) + 1;
    auto last = std::min<int>(count, int((adj->get_value() + adj->get_page_size()) / 32));
    _range.set_text(count && last >= first ? Glib::ustring::compose(_("%1–%2 of %3"), first, last, count) : "");
}

void ExportFileList::refresh(Plan const &plan, std::vector<Result> const *results)
{
    std::vector<Line> next;
    for (std::size_t i = 0; i < plan.outputs.size(); ++i) {
        auto const &out = plan.outputs[i];
        auto add = [&](std::string const &name, bool conflict, std::string size) {
            std::string state = conflict ? _("! Replace") : _("New");
            std::string detail = name;
            bool alert = conflict;
            if (results) {
                auto const &r = results->at(i);
                alert = r.outcome == Outcome::Failed || !r.report.findings.empty();
                if (r.outcome == Outcome::Failed) {
                    state = _("! Failed");
                    size = r.reason;
                }
                else if (r.outcome == Outcome::Cancelled) state = _("Cancelled");
                else state = alert ? _("! Findings") : _("Written");
                detail += "\n" + r.reason + r.report.details(true);
            }
            next.push_back({Glib::path_get_basename(name), size, state, detail, alert});
        };
        add(out.file.filename, out.file.conflict, out.pixels ? dimensions(out.pixels->width, out.pixels->height) :
            Glib::ustring::compose(ngettext("%1 page", "%1 pages", out.pages), out.pages).raw());
        if (out.latex_conflict) add(out.latex_name(), *out.latex_conflict, _("LaTeX text"));
    }
    std::size_t first = 0;
    while (first < next.size() && first < _lines.size() && next[first] == _lines[first]) ++first;
    auto old = _lines.size();
    _lines = std::move(next);
    if (old != first || _lines.size() != first) {
        _list->splice(first, old - first, std::vector<Glib::ustring>(_lines.size() - first, ""));
    }
    _title.set_text(Glib::ustring::compose(_("Files to create (%1)"), _lines.size()));
    range();
}

} // namespace Inkscape::UI::Dialog::ExportPlanning
