// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include <giomm/simpleaction.h>
#include <giomm/simpleactiongroup.h>
#include <gtest/gtest.h>
#include <gtkmm/application.h>
#include <gtkmm/builder.h>
#include <gtkmm/flowbox.h>
#include <gtkmm/flowboxchild.h>
#include <gtkmm/init.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/separator.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

#include "desktop.h"
#include "document.h"
#include "inkscape.h"
#include "io/resource.h"
#include "object/sp-namedview.h"
#include "preferences.h"
#include "selection.h"
#include "ui/toolbar/tool-order.h"
#include "ui/toolbar/tool-toolbar.h"
#include "ui/toolbar/toolbar.h"
#include "ui/toolbar/toolbars.h"
#include "ui/util.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/unit-menu.h"
#include "util/scope_exit.h"
#include "util/units.h"
#include "widgets/spw-utilities.h"

namespace Inkscape::UI::Toolbar {
namespace {

using ToolOrder::Order;

TEST(ToolOrderModel, ACompleteOrderRoundTripsAndResetNotifies)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(ToolOrder::PATH);
    Order const defaults{"Select", "Node", "3DBox", "Mesh"};
    Order const moved{"Mesh", "Select", "Node", "3DBox"};
    std::vector<Order> updates;
    auto watch = prefs->createObserver(ToolOrder::PATH, [&] { updates.push_back(ToolOrder::read(defaults)); });
    EXPECT_EQ(ToolOrder::read(defaults), defaults);
    EXPECT_FALSE(prefs->getEntry(ToolOrder::PATH).isSet());
    ASSERT_TRUE(ToolOrder::write(defaults, moved));
    EXPECT_EQ(ToolOrder::read(defaults), moved);
    EXPECT_TRUE(ToolOrder::write(defaults, moved));
    EXPECT_TRUE(ToolOrder::write(defaults, defaults));
    EXPECT_TRUE(prefs->getString(ToolOrder::PATH).empty());
    EXPECT_EQ(updates, (std::vector<Order>{moved, defaults}));
}

TEST(ToolOrderModel, InvalidAndDifferentToolSetsCannotLoseButtonsOrChangeTheProfile)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    Order const defaults{"Select", "Node", "Mesh"};
    Order const moved{"Mesh", "Select", "Node"};
    ASSERT_TRUE(ToolOrder::write(defaults, moved));
    for (Order const &bad : {Order{}, Order{"Node", "Select"}, Order{"Mesh", "Select", "Mesh"},
                             Order{"Mesh", "Node", "Other"}, Order{"Select", "Node", "Mesh", "Extra"}}) {
        EXPECT_FALSE(ToolOrder::write(defaults, bad));
        EXPECT_EQ(ToolOrder::read(bad), bad);
    }
    EXPECT_FALSE(ToolOrder::write({"Node", "Node"}, {"Node", "Node"}));
    EXPECT_FALSE(ToolOrder::write({"Node,Mesh"}, {"Node,Mesh"}));
    EXPECT_EQ(ToolOrder::read(defaults), moved);
    for (auto bad : {"Mesh,Node", "Mesh,Node,Mesh", "Mesh,,Node", "Mesh,Node,Other", "Node,Mesh,Select,"}) {
        prefs->setString(ToolOrder::PATH, bad);
        EXPECT_EQ(ToolOrder::read(defaults), defaults);
        EXPECT_EQ(prefs->getString(ToolOrder::PATH), bad);
    }
}

class ToolOrderToolbar : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (g_strcmp0(std::getenv("INKSCAPE_TEST_GUI"), "1")) GTEST_SKIP();
        if (!Application::exists()) Application::create(false);
        gtk_init();
        Gtk::init_gtkmm_internals();
    }
};

TEST_F(ToolOrderToolbar, SelectionUnitsSurviveGuidesButFollowRulersAndDocumentChanges)
{
    // The first desktop creates the Shortcuts singleton. It needs a GTK
    // application to own its list store, even without showing a window.
    auto const prior = Gio::Application::get_default();
    static auto const app = Gtk::Application::create({}, Gio::Application::Flags::NON_UNIQUE);
    Gio::Application::set_default(app);
    auto restore_app = scope_exit([&] {
        if (prior) Gio::Application::set_default(prior);
        else Gio::Application::unset_default();
    });
    Widget::register_all();
    auto restore = Preferences::get()->temporaryPreferences();
    auto const svg = std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='200'>"
        "<rect id='box' width='96' height='48'/></svg>");
    auto one = SPDocument::createNewDocFromMem(svg);
    auto two = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(one && two);
    auto view = one->getNamedView();
    view->setDisplayUnit("mm");
    two->getNamedView()->setDisplayUnit("in");
    one->ensureUpToDate();
    two->ensureUpToDate();
    SPDesktop first(view), second(two->getNamedView());
    INKSCAPE.add_desktop(&first);
    INKSCAPE.add_desktop(&second);
    auto unregister = scope_exit([&] {
        INKSCAPE.remove_desktop(&second);
        INKSCAPE.remove_desktop(&first);
    });
    first.setTool("/tools/select");
    second.setTool("/tools/select");
    first.getSelection()->set(one->getObjectById("box"));
    second.getSelection()->set(two->getObjectById("box"));
    Gtk::Window host;
    Toolbars bars;
    host.set_child(bars);
    auto activate = [&](SPDesktop &desktop) {
        bars.setTool(desktop.getTool());
        bars.setActiveUnit(desktop.getNamedView()->getDisplayUnit());
    };
    activate(first);
    auto toolbar = bars.get_current_toolbar();
    ASSERT_TRUE(toolbar);
    auto menu = dynamic_cast<Widget::UnitMenu *>(find_widget_by_name(*toolbar, "unit-tracker", false));
    ASSERT_TRUE(menu);
    auto index = [&](char const *abbr) {
        auto model = menu->get_model();
        for (guint i = 0; i < model->get_n_items(); ++i) {
            auto unit = std::dynamic_pointer_cast<Util::UnitObject>(model->get_object(i));
            if (unit && unit->unit.abbr == abbr) return i;
        }
        return guint(-1);
    };
    auto const mm = index("mm"), pt = index("pt"), inch = index("in");
    ASSERT_TRUE(mm != guint(-1) && pt != guint(-1) && inch != guint(-1));
    ASSERT_EQ(menu->get_selected(), mm);
    menu->set_selected(pt);

    // Forward the same named-view notifications as the desktop widget.
    unsigned notifications = 0;
    sigc::scoped_connection watch = view->connectModified([&](auto, unsigned flags) {
        if (flags & SP_OBJECT_MODIFIED_FLAG) {
            ++notifications;
            bars.setActiveUnit(view->getDisplayUnit());
        }
    });
    view->toggleShowGuides();
    one->ensureUpToDate();
    EXPECT_GT(notifications, 0u);
    EXPECT_EQ(menu->get_selected(), pt);
    view->setDisplayUnit("in");
    one->ensureUpToDate();
    EXPECT_EQ(menu->get_selected(), inch);
    watch.disconnect();

    // The cached Selection toolbar is reused, even when the new ruler unit matches.
    menu->set_selected(pt);
    activate(second);
    EXPECT_EQ(menu->get_selected(), inch);
    menu->set_selected(mm);
    activate(first);
    EXPECT_EQ(menu->get_selected(), inch);
    menu->set_selected(pt);
    bars.setTool(nullptr);
    activate(first);
    EXPECT_EQ(menu->get_selected(), inch);
}

// Build the same button tree as a desktop, without opening a window.
struct Buttons {
    // A window roots the buttons so GTK resolves action names. Never present it.
    Gtk::Window host;
    Gtk::ScrolledWindow *toolbar;

    Buttons()
    {
        auto builder = Gtk::Builder::create_from_file(IO::Resource::get_filename(IO::Resource::UIS, "toolbar-tool.ui"));
        toolbar = builder->get_widget<Gtk::ScrolledWindow>("tool-toolbar");
        if (toolbar) host.set_child(*toolbar);
    }

    struct State {
        Order ids;
        std::vector<Gtk::FlowBox *> boxes;
        std::vector<Gtk::Separator *> separators;
        std::vector<Gtk::ToggleButton *> buttons;
    };

    State state()
    {
        State result;
        for_each_descendant(*toolbar, [&](Gtk::Widget &widget) {
            if (auto box = dynamic_cast<Gtk::FlowBox *>(&widget)) {
                result.boxes.push_back(box);
                for (int i = 0; auto row = box->get_child_at_index(i); ++i) {
                    auto button = dynamic_cast<Gtk::ToggleButton *>(row->get_child());
                    if (!button) break;
                    result.ids.push_back(sp_get_action_target(button).raw());
                    result.buttons.push_back(button);
                }
            }
            if (auto separator = dynamic_cast<Gtk::Separator *>(&widget)) result.separators.push_back(separator);
            return ForEachResult::_continue;
        });
        return result;
    }
};

TEST_F(ToolOrderToolbar, LiveAndNewWindowsKeepButtonsActionsAndHiddenSlots)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(ToolOrder::PATH);
    auto const mesh = ToolToolbar::get_tool_visible_button_path("Mesh");
    auto const pages = ToolToolbar::get_tool_visible_button_path("Pages");
    prefs->setBool(mesh, false);
    prefs->setBool(pages, false);
    prefs->setInt("/toolbox/tools/width", 91);
    prefs->setInt("/toolbox/tools/iconsize", 32);
    Order const original{"Select", "Node", "Pen", "Rect", "Arc", "Star", "Text", "Booleans", "Gradient", "Mesh",
                         "Dropper", "Pencil", "Calligraphic", "PaintBucket", "Spiral", "3DBox", "Tweak", "Spray",
                         "Eraser", "Connector", "LPETool", "Measure", "Zoom", "Pages"};
    Order catalog;
    for (auto const &tool : ToolOrder::catalog()) {
        EXPECT_FALSE(tool.icon.empty());
        catalog.push_back(tool.id);
    }
    ASSERT_EQ(catalog, original);
    Buttons first;
    ASSERT_TRUE(first.toolbar);
    auto group = Gio::SimpleActionGroup::create();
    auto action = Gio::SimpleAction::create_radio_string("tool-switch", "Select");
    group->add_action(action);
    first.host.insert_action_group("win", group);
    ToolToolbar::ButtonLayout layout(*first.toolbar);
    auto const before = first.state();
    ASSERT_EQ(before.ids, original);
    ASSERT_EQ(before.boxes.size(), 6u);
    ASSERT_EQ(before.separators.size(), 5u);
    EXPECT_FALSE(prefs->getEntry(ToolOrder::PATH).isSet());
    Glib::ustring active;
    auto activate = [&](Gtk::ToggleButton *button, char const *expected) {
        ASSERT_TRUE(button->get_sensitive());
        g_signal_emit_by_name(button->gobj(), "clicked");
        action->get_state(active);
        EXPECT_EQ(active.raw(), expected);
    };
    activate(before.buttons[1], "Node");
    activate(before.buttons[0], "Select");

    auto moved = original;
    std::swap(moved[0], moved[9]);
    std::swap(moved[1], moved.back());
    ASSERT_TRUE(ToolOrder::write(original, moved));
    auto const after = first.state();
    ASSERT_EQ(after.ids, moved);
    EXPECT_EQ(after.boxes, before.boxes);
    EXPECT_EQ(after.separators, before.separators);
    EXPECT_EQ(after.buttons[9], before.buttons[0]);
    EXPECT_EQ(after.buttons[0], before.buttons[9]);
    EXPECT_FALSE(after.buttons[0]->get_parent()->get_visible());
    EXPECT_FALSE(after.separators[0]->get_visible());
    action->get_state(active);
    EXPECT_EQ(active, "Select");
    activate(after.buttons.back(), "Node");

    Buttons second;
    ASSERT_TRUE(second.toolbar);
    {
        ToolToolbar::ButtonLayout another(*second.toolbar);
        ASSERT_EQ(second.state().ids, moved);
        prefs->setBool(mesh, true);
        for (auto view : {&first, &second}) {
            auto const state = view->state();
            EXPECT_TRUE(state.buttons.front()->get_parent()->get_visible());
            EXPECT_TRUE(state.separators.front()->get_visible());
            EXPECT_EQ(state.boxes.front()->get_max_children_per_line(), 1u);
        }
        prefs->setBool(pages, true);
        EXPECT_EQ(after.boxes.front()->get_max_children_per_line(), 2u);
        EXPECT_EQ(second.state().boxes.front()->get_max_children_per_line(), 2u);
        ASSERT_TRUE(ToolOrder::write(original, original));
        EXPECT_EQ(first.state().buttons, before.buttons);
        EXPECT_EQ(second.state().ids, original);
    }
    // Closing one window disconnects only its own observers.
    ASSERT_TRUE(ToolOrder::write(original, moved));
    EXPECT_EQ(first.state().ids, moved);
    EXPECT_EQ(second.state().ids, original);
    EXPECT_TRUE(prefs->getBool(mesh) && prefs->getBool(pages));
    EXPECT_EQ(prefs->getInt("/toolbox/tools/width"), 91);
    EXPECT_EQ(prefs->getInt("/toolbox/tools/iconsize"), 32);
}

} // namespace
} // namespace Inkscape::UI::Toolbar
