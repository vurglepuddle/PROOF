// SPDX-License-Identifier: GPL-2.0-or-later
#include "arrange-tools.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <glibmm/i18n.h>
#include <gtk/gtk.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/dialog.h>
#include <gtkmm/dragsource.h>
#include <gtkmm/droptarget.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/stylecontext.h>
#include <gtkmm/widgetpaintable.h>
#include <sigc++/adaptors/track_obj.h>

#include "actions/actions-extra-data.h"
#include "inkscape-application.h"
#include "preferences.h"
#include "ui/accessible-status.h"
#include "ui/dialog-run.h"
#include "ui/toolbar/tool-order.h"
#include "ui/toolbar/tool-toolbar.h"
#include "util/value-utils.h"

namespace Inkscape::UI::Dialog {
namespace {

namespace Order = Toolbar::ToolOrder;
namespace Value = Util::GlibValue;

Glib::ustring tool_name(std::string const &id)
{
    if (id == "Node") return _("Direct Selection");
    if (id == "Dropper") return _("Eyedropper");
    if (auto app = InkscapeApplication::instance()) {
        auto label = app->get_action_extra_data().get_label_for_action("win.tool-switch('" + id + "')");
        if (!label.empty()) return label;
    }
    return id;
}

class ArrangeTools final : public Gtk::Dialog
{
public:
    ArrangeTools();

private:
    void add_row(int index, Glib::RefPtr<Gtk::CssProvider> const &css);
    void refresh(int position);
    void update();
    void move(int from, int to);
    void step(int delta);
    void clear_drop();
    void apply(int response);

    struct Tool { std::string icon; Glib::ustring name; };
    struct Slot { Gtk::ListBoxRow *row; Gtk::Image *icon; Gtk::Label *label; };
    // A drag carries only a weak reference to this dialog's current move.
    struct Drag { int from; };
    using Token = std::weak_ptr<Drag>;
    std::shared_ptr<Drag> _drag;
    Gtk::ListBoxRow *_drop = nullptr;
    std::map<std::string, Tool> _tools;
    Order::Order _defaults, _initial, _order;
    std::vector<Slot> _slots;
    Gtk::Label _status;
    Gtk::Button _up{_("Move _Up"), true};
    Gtk::Button _down{_("Move _Down"), true};
    Gtk::Button _reset{_("_Reset order"), true};
    Gtk::Button *_apply;
    Gtk::ListBox _list;
};

ArrangeTools::ArrangeTools()
    : Gtk::Dialog(_("Arrange tools"), true)
{
    set_name("ArrangeTools");
    set_default_size(400, 520);
    auto body = get_content_area();
    body->set_margin(12);
    body->set_spacing(8);
    auto hint = Gtk::make_managed<Gtk::Label>(
        _("Drag a tool or select it and press Alt+Up or Alt+Down. Hidden tools keep their place when shown."));
    hint->set_wrap();
    hint->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    hint->set_xalign(0);
    body->append(*hint);

    auto scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll->set_min_content_height(180);
    scroll->set_has_frame();
    scroll->set_vexpand();
    scroll->set_child(_list);
    body->append(*scroll);
    _list.set_name("ToolOrder");
    _list.set_selection_mode(Gtk::SelectionMode::BROWSE);
    _list.set_activate_on_single_click(false);
    gtk_accessible_update_property(GTK_ACCESSIBLE(_list.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Tool order"), -1);
    _status.set_name("ToolPosition");
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_list.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _status.gobj(), nullptr, -1);
    _status.set_xalign(0);
    _status.set_ellipsize(Pango::EllipsizeMode::END);
    body->append(_status);

    auto moves = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    _up.set_name("MoveToolUp");
    _down.set_name("MoveToolDown");
    _reset.set_name("ResetToolOrder");
    _reset.set_hexpand();
    _reset.set_halign(Gtk::Align::END);
    for (auto button : {&_up, &_down, &_reset}) {
        if (auto label = dynamic_cast<Gtk::Label *>(button->get_child())) {
            label->set_wrap();
            label->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        }
        moves->append(*button);
    }
    body->append(*moves);
    add_button(_("_Cancel"), Gtk::ResponseType::CANCEL);
    _apply = add_button(_("_Apply"), Gtk::ResponseType::APPLY);
    _apply->add_css_class("suggested-action");

    auto css = Gtk::CssProvider::create();
    css->load_from_string(R"css(
        row { padding: 6px 10px; }
        row:focus { outline: 2px solid #00ffff; outline-offset: -3px; box-shadow: inset 0 0 0 4px #101820; }
        row.above { box-shadow: inset 0 1px #101820, inset 0 4px #00ffff, inset 0 5px #101820; }
        row.below { box-shadow: inset 0 -1px #101820, inset 0 -4px #00ffff, inset 0 -5px #101820; }
    )css");
    for (auto const &tool : Order::catalog()) {
        auto name = tool_name(tool.id);
        auto path = Toolbar::ToolToolbar::get_tool_visible_button_path(tool.id);
        if (!Preferences::get()->getBool(path, true)) name = Glib::ustring::compose(_("%1 (hidden)"), name);
        _tools.emplace(tool.id, Tool{tool.icon, name});
        _defaults.push_back(tool.id);
        add_row(int(_slots.size()), css);
    }
    if (_defaults.empty()) {
        _status.set_text(_("The current toolbox layout cannot be rearranged."));
        for (auto button : {&_up, &_down, &_reset, _apply}) button->set_sensitive(false);
        return;
    }
    _initial = _order = Order::read(_defaults);
    _list.signal_row_selected().connect([this](auto) { update(); });
    _up.signal_clicked().connect([this] { step(-1); });
    _down.signal_clicked().connect([this] { step(1); });
    _reset.signal_clicked().connect([this] {
        auto selected = _list.get_selected_row();
        auto const id = _order[selected ? selected->get_index() : 0];
        _order = _defaults;
        refresh(int(std::ranges::find(_order, id) - _order.begin()));
    });
    auto keys = Gtk::EventControllerKey::create();
    keys->set_name("ArrangeMoveKeys");
    keys->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    keys->signal_key_pressed().connect([this](guint key, guint, Gdk::ModifierType state) {
        if (state != Gdk::ModifierType::ALT_MASK || (key != GDK_KEY_Up && key != GDK_KEY_Down)) return false;
        step(key == GDK_KEY_Up ? -1 : 1);
        return true;
    }, false);
    _list.add_controller(keys);
    signal_response().connect(sigc::mem_fun(*this, &ArrangeTools::apply), false);
    refresh(0);
}

void ArrangeTools::add_row(int index, Glib::RefPtr<Gtk::CssProvider> const &css)
{
    // Keep the actual GTK rows in place throughout a drag. Only the
    // displayed tool changes, so no gesture or focus owner is destroyed.
    auto row = Gtk::make_managed<Gtk::ListBoxRow>();
    row->set_activatable(false);
    row->set_cursor("grab");
    row->get_style_context()->add_provider(css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    auto line = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
    auto number = Gtk::make_managed<Gtk::Label>(std::to_string(index + 1));
    number->set_width_chars(2);
    number->set_xalign(1);
    auto icon = Gtk::make_managed<Gtk::Image>();
    icon->set_pixel_size(22);
    auto label = Gtk::make_managed<Gtk::Label>();
    label->set_name("ToolName");
    label->set_wrap();
    label->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    label->set_xalign(0);
    label->set_hexpand();
    line->append(*number);
    line->append(*icon);
    line->append(*label);
    line->append(*Gtk::make_managed<Gtk::Label>("⋮⋮"));
    row->set_child(*line);
    _slots.push_back({row, icon, label});
    _list.append(*row);

    auto source = Gtk::DragSource::create();
    source->set_actions(Gdk::DragAction::MOVE);
    source->set_icon(Gtk::WidgetPaintable::create(*icon), 0, 0);
    source->signal_prepare().connect([this, index](double, double) {
        _drag = std::make_shared<Drag>(Drag{index});
        return Gdk::ContentProvider::create(Value::create<Token>(_drag));
    }, false);
    source->signal_drag_end().connect(sigc::track_object([this](auto const &, bool) {
        _drag.reset();
        clear_drop();
    }, *this));
    row->add_controller(source);

    auto target = Gtk::DropTarget::create(Value::type<Token>(), Gdk::DragAction::MOVE);
    auto motion = [this, row, index](double, double y) {
        if (!_drag) return Gdk::DragAction{};
        bool const above = y < row->get_height() / 2.0;
        if (_drop == row && row->has_css_class(above ? "above" : "below")) return Gdk::DragAction::MOVE;
        clear_drop();
        _drop = row;
        row->add_css_class(above ? "above" : "below");
        _status.set_text(Glib::ustring::compose(above ? _("Place %1 before %2") : _("Place %1 after %2"),
                                              _tools.at(_order[_drag->from]).name, _tools.at(_order[index]).name));
        return Gdk::DragAction::MOVE;
    };
    target->signal_enter().connect(motion, false);
    target->signal_motion().connect(motion, false);
    target->signal_leave().connect(sigc::track_object([this, row] { if (_drop == row) clear_drop(); }, *this));
    auto drop = [this, row, index](Glib::ValueBase const &value, double, double y) {
        auto token = Value::get<Token>(value);
        if (!token || !_drag || token->lock() != _drag) return false;
        int const from = _drag->from;
        int const gap = index + (y >= row->get_height() / 2.0);
        move(from, gap - (from < gap));
        return true;
    };
    target->signal_drop().connect(sigc::track_object(drop, *this), false);
    row->add_controller(target);
}

void ArrangeTools::clear_drop()
{
    if (!_drop) return;
    _drop->remove_css_class("above");
    _drop->remove_css_class("below");
    _drop = nullptr;
    update();
}

void ArrangeTools::refresh(int position)
{
    _drag.reset();
    clear_drop();
    for (std::size_t i = 0; i < _order.size(); ++i) {
        auto const &tool = _tools.at(_order[i]);
        auto const &slot = _slots[i];
        slot.row->set_name("ArrangeTool-" + _order[i]);
        slot.icon->set_from_icon_name(tool.icon);
        slot.label->set_text(tool.name);
        gtk_accessible_update_property(GTK_ACCESSIBLE(slot.row->gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       tool.name.c_str(), -1);
    }
    auto &row = *_slots[position].row;
    _list.select_row(row);
    row.grab_focus();
    update();
    announce_status(_list, _status.get_text());
}

void ArrangeTools::update()
{
    auto row = _list.get_selected_row();
    auto const index = row ? row->get_index() : -1;
    _up.set_sensitive(index > 0);
    _down.set_sensitive(index >= 0 && index + 1 < int(_order.size()));
    _reset.set_sensitive(_order != _defaults);
    _apply->set_sensitive(_order != _initial);
    if (row) _status.set_text(Glib::ustring::compose(_("%1, position %2 of %3"), _tools.at(_order[index]).name,
                                                     index + 1, _order.size()));
}

void ArrangeTools::step(int delta)
{
    if (auto row = _list.get_selected_row()) {
        int const from = row->get_index();
        if (from + delta >= 0 && from + delta < int(_order.size())) move(from, from + delta);
    }
}

void ArrangeTools::move(int from, int to)
{
    auto id = _order[from];
    _order.erase(_order.begin() + from);
    _order.insert(_order.begin() + to, id);
    refresh(to);
}

void ArrangeTools::apply(int response)
{
    if (response != Gtk::ResponseType::APPLY || _order == _initial) return;
    if (Order::read(_defaults) == _initial && Order::write(_defaults, _order)) return;
    g_signal_stop_emission_by_name(gobj(), "response");
    _status.set_text(_("The tool order changed. Cancel and reopen Arrange tools to try again."));
    _status.set_wrap();
    _status.set_ellipsize(Pango::EllipsizeMode::NONE);
}

} // namespace

void show_arrange_tools(Gtk::Root *parent)
{
    dialog_show_modal_and_selfdestruct(std::make_unique<ArrangeTools>(), parent);
}

} // namespace Inkscape::UI::Dialog
