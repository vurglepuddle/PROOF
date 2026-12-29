// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file
 * Toolbar for Tools.
 */
/* Authors:
 *   Mike Kowalski (Popovers)
 *   Martin Owens (Tool button categories)
 *   Jonathon Neuhauser (Open tool preferences)
 *   Tavmjong Bah
 *
 * Copyright (C) 2023 Tavmjong Bah
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <algorithm>
#include <set>
#include <glibmm/i18n.h>
#include <gtkmm/flowbox.h>
#include <gtkmm/flowboxchild.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/image.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/separator.h>
#include <gtkmm/viewport.h>

#include "tool-order.h"
#include "tool-toolbar.h"
#include "desktop.h"
#include "inkscape-application.h"
#include "inkscape-window.h"
#include "io/resource.h"
#include "ui/tools/tool-base.h"
#include "ui/widget/canvas.h"
#include "actions/actions-tools.h" // Function to open tool preferences.
#include "ui/builder-utils.h"
#include "ui/controller.h"
#include "ui/util.h"
#include "ui/widget/generic/popover-menu.h"
#include "ui/widget/fill-stroke-controls.h"
#include "widgets/spw-utilities.h" // Find action target

namespace Inkscape::UI::Toolbar {

namespace {

bool valid_ids(ToolOrder::Order const &ids)
{
    std::set<std::string> seen;
    for (auto const &id : ids) {
        if (id.empty() || !seen.insert(id).second) return false;
        for (auto c : id) {
            if (!g_ascii_isalnum(c) && c != '-' && c != '_' && c != '.') return false;
        }
    }
    return !ids.empty();
}

struct ButtonSlot {
    Gtk::FlowBox *box;
    int index;
    Gtk::FlowBoxChild *child;
    ToolOrder::Tool tool;
};

ToolOrder::Order targets(std::vector<ButtonSlot> const &slots)
{
    ToolOrder::Order ids;
    for (auto const &slot : slots) ids.push_back(slot.tool.id);
    return ids;
}

// A custom toolbar can have arbitrary controls. Only rearrange the known
// structure, and use its own group sizes and original visual order.
std::vector<ButtonSlot> button_slots(Gtk::ScrolledWindow &toolbar)
{
    auto root = toolbar.get_child();
    if (auto viewport = dynamic_cast<Gtk::Viewport *>(root)) root = viewport->get_child();
    if (!dynamic_cast<Gtk::Box *>(root)) return {};
    std::vector<ButtonSlot> slots;
    for (auto group = root->get_first_child(); group; group = group->get_next_sibling()) {
        if (dynamic_cast<Gtk::Separator *>(group)) continue;
        auto box = dynamic_cast<Gtk::FlowBox *>(group);
        if (!box || !box->get_first_child()) return {};
        int index = 0;
        for (auto row = box->get_first_child(); row; row = row->get_next_sibling()) {
            auto child = dynamic_cast<Gtk::FlowBoxChild *>(row);
            auto button = child ? dynamic_cast<Gtk::ToggleButton *>(child->get_child()) : nullptr;
            if (!button || button->get_action_name() != "win.tool-switch") return {};
            auto image = dynamic_cast<Gtk::Image *>(button->get_child());
            if (!image || image->get_icon_name().empty()) return {};
            slots.push_back({box, index++, child, {sp_get_action_target(button).raw(), image->get_icon_name().raw()}});
        }
    }
    if (!valid_ids(targets(slots))) return {};
    return slots;
}

void arrange(std::vector<ButtonSlot> const &slots)
{
    // The slots are the original positions. Each button, with its radio
    // group, action and gestures, moves as a unit with its FlowBoxChild.
    auto const order = ToolOrder::read(targets(slots));
    for (std::size_t i = 0; i < slots.size(); ++i) {
        auto const &dest = slots[i];
        auto const source = std::find_if(slots.begin(), slots.end(), [&](auto const &slot) {
            return slot.tool.id == order[i];
        });
        auto child = source->child;
        if (dest.box->get_child_at_index(dest.index) == child) continue;
        auto parent = static_cast<Gtk::FlowBox *>(child->get_parent());
        child->reference();
        parent->remove(*child);
        dest.box->insert(*child, dest.index);
        child->unreference();
    }
}

} // namespace

std::vector<ToolOrder::Tool> ToolOrder::catalog()
{
    // An optional editor should be unavailable if its UI resource cannot
    // be loaded. The normal create_builder() treats this as a fatal error.
    try {
        auto const path = IO::Resource::get_filename(IO::Resource::UIS, "toolbar-tool.ui");
        if (path.empty()) return {};
        auto builder = Gtk::Builder::create_from_file(path);
        auto root = builder->get_object("tool-toolbar");
        auto toolbar = dynamic_cast<Gtk::ScrolledWindow *>(root.get());
        if (!toolbar) return {};
        std::vector<Tool> tools;
        for (auto const &slot : button_slots(*toolbar)) tools.push_back(slot.tool);
        return tools;
    } catch (Glib::Error const &) {
        return {};
    }
}

ToolOrder::Order ToolOrder::read(Order const &defaults)
{
    auto const saved = Preferences::get()->getString(PATH).raw();
    if (saved.empty() || !valid_ids(defaults)) return defaults;
    // Require the exact set so a different resource cannot lose buttons or
    // silently move its own extra tools. Keep the saved value for its owner.
    Order order;
    for (std::size_t from = 0; ; ) {
        auto const comma = saved.find(',', from);
        order.push_back(saved.substr(from, comma - from));
        if (comma == std::string::npos) break;
        if (order.size() >= defaults.size()) return defaults;
        from = comma + 1;
    }
    return std::is_permutation(defaults.begin(), defaults.end(), order.begin(), order.end()) ? order : defaults;
}

bool ToolOrder::write(Order const &defaults, Order const &next)
{
    if (!valid_ids(defaults) || !std::is_permutation(defaults.begin(), defaults.end(), next.begin(), next.end())) {
        return false;
    }
    std::string saved;
    if (next != defaults) {
        for (auto const &id : next) {
            if (!saved.empty()) saved += ',';
            saved += id;
        }
    }
    auto prefs = Preferences::get();
    // An empty value restores the resource's order and notifies open windows.
    if (prefs->getString(PATH).raw() != saved) prefs->setString(PATH, saved);
    return true;
}

ToolToolbar::ButtonLayout::ButtonLayout(Gtk::ScrolledWindow &toolbar)
{
    auto prefs = Preferences::get();
    _buttons = prefs->createObserver(tools_button_path, [&toolbar] { set_visible_buttons(toolbar); });
    auto slots = button_slots(toolbar);
    if (!slots.empty()) {
        arrange(slots);
        _order = prefs->createObserver(ToolOrder::PATH, [&toolbar, slots = std::move(slots)] {
            arrange(slots);
            set_visible_buttons(toolbar);
        });
    }
    set_visible_buttons(toolbar);
}

ToolToolbar::ToolToolbar(InkscapeWindow *window)
    : _context_menu{makeContextMenu(window)}
{
    set_name("ToolToolbar");
    set_orientation(Gtk::Orientation::VERTICAL);

    auto builder = Inkscape::UI::create_builder("toolbar-tool.ui");
    auto &tool_toolbar = UI::get_widget<Gtk::ScrolledWindow>(builder, "tool-toolbar");
    tool_toolbar.set_halign(Gtk::Align::FILL);
    tool_toolbar.set_vexpand(false);
    tool_toolbar.set_propagate_natural_height(true);

    attachHandlers(builder, window);

    _popoverbin.setChild(&tool_toolbar);
    _popoverbin.setPopover(_context_menu.get());
    _popoverbin.set_hexpand(true);
    _popoverbin.set_vexpand(false);
    append(_popoverbin);
    _paint_controls = std::make_unique<UI::Widget::FillStrokeControls>();
    append(*_paint_controls);
    using Command = UI::Widget::FillStrokeControls::Command;
    constexpr std::array names{"paint-toggle-target", "paint-swap", "paint-defaults", "paint-color", "paint-gradient", "paint-none"};
    constexpr std::array commands{Command::ToggleTarget, Command::Swap, Command::Defaults, Command::Color, Command::Gradient, Command::None};
    for (std::size_t i = 0; i < names.size(); ++i) {
        _paint_actions[i] = Gio::SimpleAction::create(names[i]);
        _paint_activated[i] = _paint_actions[i]->signal_activate().connect([this, command = commands[i]](auto const &) {
            _paint_controls->execute(command);
        });
        _paint_actions[i]->set_enabled(false);
        window->add_action(_paint_actions[i]);
    }
    _focus_changed = window->property_focus_widget().signal_changed().connect([this] { updatePaintActions(); });
    InkscapeApplication::instance()->get_action_extra_data().add_data({
        {"win.paint-toggle-target", N_("Switch fill/stroke target"), N_("Color"), N_("Activate the other paint target")},
        {"win.paint-swap", N_("Swap fill and stroke"), N_("Color"), N_("Swap the selected paints or the drawing defaults")},
        {"win.paint-defaults", N_("Default fill and stroke"), N_("Color"), N_("Set white fill and black stroke")},
        {"win.paint-color", N_("Last solid color"), N_("Color"), N_("Apply the last solid color of the active fill or stroke target")},
        {"win.paint-gradient", N_("Last gradient"), N_("Color"), N_("Apply the last gradient of the active fill or stroke target")},
        {"win.paint-none", N_("No paint"), N_("Color"), N_("Remove paint from the active fill or stroke target")}
    });

    _button_layout = std::make_unique<ButtonLayout>(tool_toolbar);
}

ToolToolbar::~ToolToolbar()
{
    _focus_changed.disconnect();
    _tool_changed.disconnect();
    _desktop_destroyed.disconnect();
    // GtkApplicationWindow disposes its action map before destroying its children.
    // The window owns the actions; only disconnect our callbacks here, without
    // accessing that already disposed parent. Our RefPtrs keep the actions alive.
    for (auto &connection : _paint_activated) connection.disconnect();
    for (auto const &action : _paint_actions) action->set_enabled(false);
    _paint_controls->setDesktop(nullptr);
}

void ToolToolbar::setDesktop(SPDesktop *desktop)
{
    _tool_changed.disconnect();
    _desktop_destroyed.disconnect();
    _desktop = desktop;
    _paint_controls->setDesktop(desktop);
    if (_desktop) {
        _tool_changed = _desktop->connectEventContextChanged([this](auto, auto) { updatePaintActions(); });
        _desktop_destroyed = _desktop->connectDestroy([this](auto) { setDesktop(nullptr); });
    }
    updatePaintActions();
}

void ToolToolbar::updatePaintActions()
{
    bool enabled = _desktop && _desktop->getCanvas()->has_focus() && _desktop->getTool() &&
                   _desktop->getTool()->getPrefsPath() != "/tools/text";
    for (auto const &action : _paint_actions) action->set_enabled(enabled);
}

void ToolToolbar::set_visible_buttons(Gtk::ScrolledWindow &tool_toolbar)
{
    int buttons_before_separator = 0;
    Gtk::Widget* last_sep = nullptr;
    Gtk::FlowBox* last_box = nullptr;
    Inkscape::Preferences *prefs = Inkscape::Preferences::get();

    // We recurse from the ScrolledWindow, not this, to skip context PopoverMenu
    for_each_descendant(tool_toolbar, [&](Gtk::Widget &widget) {
        if (auto const flowbox = dynamic_cast<Gtk::FlowBox *>(&widget)) {
            flowbox->set_visible(true);
            flowbox->set_max_children_per_line(1);
            last_box = flowbox;
        } else if (auto const btn = dynamic_cast<Gtk::Button *>(&widget)) {
            if (!last_box || !dynamic_cast<Gtk::FlowBoxChild *>(btn->get_parent())) return ForEachResult::_continue;
            auto const name = sp_get_action_target(btn);
            auto show = prefs->getBool(get_tool_visible_button_path(name), true);
            auto const parent = btn->get_parent();
            if (show) {
                parent->set_visible(true);
                ++buttons_before_separator;
                // keep the max_children up to date improves display.
                last_box->set_max_children_per_line(buttons_before_separator);
                last_sep = nullptr;
            } else {
                parent->set_visible(false);
            }
        } else if (auto const sep = dynamic_cast<Gtk::Separator *>(&widget)) {
            if (buttons_before_separator <= 0) {
                sep->set_visible(false);
            } else {
                sep->set_visible(true);
                buttons_before_separator = 0;
                last_sep = sep;
            }
        }
        return ForEachResult::_continue;
    });

    if (last_sep) {
        // hide trailing separator
        last_sep->set_visible(false);
    }
}

// We should avoid passing in the window in Gtk4 by turning "tool_preferences()" into an action.
std::unique_ptr<UI::Widget::PopoverMenu> ToolToolbar::makeContextMenu(InkscapeWindow *window)
{
    Glib::ustring icon_name;
    auto prefs = Inkscape::Preferences::get();
    if (prefs->getInt("/theme/menuIcons", 0) >= 1) {
        icon_name = "preferences-system";
    }

    auto &item = *Gtk::make_managed<UI::Widget::PopoverMenuItem>(_("Open tool preferences"), false, icon_name);
    item.signal_activate().connect([=, this] {
        tool_preferences(_context_menu_tool_name, window);
        _context_menu_tool_name.clear();
    });

    auto menu = std::make_unique<UI::Widget::PopoverMenu>(Gtk::PositionType::BOTTOM);
    menu->append(item);
    return menu;
}

void ToolToolbar::showContextMenu(InkscapeWindow *window, Gtk::Button &button, Glib::ustring const &tool_name)
{
    _context_menu_tool_name = tool_name;
    _context_menu->popup_at_center(button);
}

/**
 * @brief Attach handlers to all tool buttons, so that double-clicking on a tool
 *        in the toolbar opens up that tool's preferences, and a right click opens a
 *        context menu with the same functionality.
 * @param builder The builder that contains a loaded UI structure containing ToggleButtons.
 * @param window The Inkscape window which will display the preferences dialog.
 */
void ToolToolbar::attachHandlers(Glib::RefPtr<Gtk::Builder> builder, InkscapeWindow *window)
{
    for (auto &object : builder->get_objects()) {
        auto const radio = dynamic_cast<Gtk::ToggleButton *>(object.get());
        if (!radio) {
            continue;
        }

        Glib::VariantBase action_target;
        radio->get_property("action-target", action_target);
        if (!action_target.is_of_type(Glib::VARIANT_TYPE_STRING)) {
            continue;
        }

        auto tool_name = Glib::ustring((gchar const *)action_target.get_data());
        auto on_click_pressed = [=, this, tool_name = std::move(tool_name)]
                                (Gtk::GestureClick const &click,
                                 int const n_press, double /*x*/, double /*y*/)
        {
            // Open tool preferences upon double click
            auto const button = click.get_current_button();
            if (button == 1 && n_press == 2) {
                tool_preferences(tool_name, window);
                return Gtk::EventSequenceState::CLAIMED;
            }
            if (button == 3) {
                showContextMenu(window, *radio, tool_name);
                return Gtk::EventSequenceState::CLAIMED;
            }
            return Gtk::EventSequenceState::NONE;
        };

        const auto click = Gtk::GestureClick::create();
        click->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        click->set_button(0); // any
        click->signal_pressed().connect(Controller::use_state(std::move(on_click_pressed), *click), true);
        radio->add_controller(click);
    }
}

Glib::ustring ToolToolbar::get_tool_visible_button_path(const Glib::ustring& button_action_name) {
    return Glib::ustring(tools_button_path) + "/show" + button_action_name;
}

} // namespace Inkscape::UI::Toolbar

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :
