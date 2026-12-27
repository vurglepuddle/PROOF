// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <algorithm>
#include <memory>
#include <string>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <glibmm/value.h>
#include <gtk/gtk.h>
#include <gtkmm/button.h>
#include <gtkmm/dialog.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/window.h>

#include "inkscape.h"
#include "preferences.h"
#include "ui/dialog/arrange-tools.h"
#include "ui/toolbar/tool-order.h"
#include "ui/toolbar/tool-toolbar.h"
#include "ui/util.h"
#include "ui/widget/gtk-registry.h"
#include "util/scope_exit.h"

namespace Inkscape::UI::Dialog {
namespace {

namespace Tools = Toolbar::ToolOrder;

void settle()
{
    auto context = Glib::MainContext::get_default();
    for (int n = 0; n < 20; ++n) {
        for (int i = 0; i < 30 && context->iteration(false); ++i) {}
        g_usleep(4000);
    }
}

Gtk::Dialog *current()
{
    for (auto window : Gtk::Window::list_toplevels()) {
        if (window && window->get_visible() && window->get_name() == "ArrangeTools") {
            return dynamic_cast<Gtk::Dialog *>(window);
        }
    }
    return nullptr;
}

// Borrow a controller attached to this widget. All signals below are
// internal to the test window and never simulate system input.
GtkEventController *controller(Gtk::Widget &widget, GType type, char const *name = nullptr)
{
    auto all = gtk_widget_observe_controllers(GTK_WIDGET(widget.gobj()));
    auto release = scope_exit([&] { g_object_unref(all); });
    for (guint i = 0; i < g_list_model_get_n_items(all); ++i) {
        auto item = GTK_EVENT_CONTROLLER(g_list_model_get_item(all, i));
        auto unref = scope_exit([&] { g_object_unref(item); });
        if (G_TYPE_CHECK_INSTANCE_TYPE(item, type) &&
            (!name || !g_strcmp0(gtk_event_controller_get_name(item), name))) return item;
    }
    return nullptr;
}

class ArrangeToolsTest : public testing::Test
{
protected:
    void SetUp() override
    {
        if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
        static bool const ready = [] {
            if (!Application::exists()) Application::create(false);
            gtk_init();
            Gtk::init_gtkmm_internals();
            UI::Widget::register_all();
            return true;
        }();
        (void)ready;
        parent = std::make_unique<Gtk::Window>();
        parent->present();
        for (auto const &tool : Tools::catalog()) defaults.push_back(tool.id);
        ASSERT_GE(defaults.size(), 4u);
    }

    void TearDown() override
    {
        if (!parent) return;
        if (auto dialog = current()) dialog->response(Gtk::ResponseType::CANCEL);
        parent.reset();
        settle();
    }

    void open()
    {
        show_arrange_tools(parent.get());
        settle();
        auto dialog = current();
        ASSERT_TRUE(dialog && dialog->get_modal() && dialog->get_transient_for() == parent.get());
        list = dynamic_cast<Gtk::ListBox *>(UI::find_widget_by_name(*dialog, "ToolOrder", true));
        ASSERT_TRUE(list && row(0) && row(int(defaults.size()) - 1));
        ASSERT_FALSE(row(int(defaults.size())));
    }

    Gtk::ListBoxRow *row(int i) { return list->get_row_at_index(i); }
    Gtk::Widget *button(char const *name) { return UI::find_widget_by_name(*current(), name, true); }
    Tools::Order order()
    {
        Tools::Order result;
        for (int n = 0; n < int(defaults.size()); ++n) {
            auto item = row(n);
            if (!item) return {};
            auto name = item->get_name().raw();
            if (!name.starts_with("ArrangeTool-")) return {};
            result.push_back(name.substr(12));
        }
        return result;
    }

    std::unique_ptr<Gtk::Window> parent;
    Gtk::ListBox *list = nullptr;
    Tools::Order defaults;
};

TEST_F(ArrangeToolsTest, KeyboardChangesOnlyOrderAndCancelKeepsHiddenTools)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    auto const hidden = Toolbar::ToolToolbar::get_tool_visible_button_path("Node");
    prefs->setBool(hidden, false);
    prefs->setBool(Toolbar::ToolToolbar::get_tool_visible_button_path("Dropper"), true);
    prefs->setString(Tools::PATH, "");
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_EQ(order(), defaults);
    auto label = [&](char const *id) {
        auto tool = UI::find_widget_by_name(*list, std::string("ArrangeTool-") + id, true);
        return tool ? dynamic_cast<Gtk::Label *>(UI::find_widget_by_name(*tool, "ToolName", true)) : nullptr;
    };
    ASSERT_TRUE(label("Node") && label("Dropper"));
    EXPECT_EQ(label("Node")->get_text(), Glib::ustring::compose(_("%1 (hidden)"), _("Direct Selection")));
    EXPECT_EQ(label("Dropper")->get_text(), _("Eyedropper"));
    EXPECT_TRUE(label("Node")->get_wrap() && label("Node")->get_wrap_mode() == Pango::WrapMode::WORD_CHAR);
    ASSERT_TRUE(button("MoveToolUp") && button("MoveToolDown") && button("ResetToolOrder"));
    EXPECT_FALSE(button("MoveToolUp")->get_sensitive());
    EXPECT_FALSE(button("ResetToolOrder")->get_sensitive());
    ASSERT_EQ(list->get_selected_row(), row(0));
    EXPECT_FALSE(row(0)->get_activatable());
    auto keys = controller(*list, GTK_TYPE_EVENT_CONTROLLER_KEY, "ArrangeMoveKeys");
    ASSERT_TRUE(keys);
    gboolean handled = false;
    g_signal_emit_by_name(keys, "key-pressed", GDK_KEY_Down, 0u, GDK_ALT_MASK, &handled);
    EXPECT_TRUE(handled);
    auto swapped = defaults;
    std::swap(swapped[0], swapped[1]);
    EXPECT_EQ(order(), swapped);
    EXPECT_EQ(list->get_selected_row(), row(1));
    EXPECT_EQ(current()->get_focus(), row(1));
    EXPECT_TRUE(prefs->getString(Tools::PATH).empty());
    current()->response(Gtk::ResponseType::CANCEL);
    EXPECT_TRUE(prefs->getString(Tools::PATH).empty());
    ASSERT_NO_FATAL_FAILURE(open());
    EXPECT_EQ(order(), defaults);
    g_signal_emit_by_name(button("MoveToolDown")->gobj(), "clicked");
    EXPECT_EQ(order(), swapped);
    current()->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(Tools::read(defaults), swapped);
    ASSERT_NO_FATAL_FAILURE(open());
    EXPECT_EQ(order(), swapped);
    g_signal_emit_by_name(button("ResetToolOrder")->gobj(), "clicked");
    EXPECT_EQ(order(), defaults);
    EXPECT_EQ(Tools::read(defaults), swapped);
    current()->close();
    settle();
    EXPECT_FALSE(current());
    EXPECT_EQ(Tools::read(defaults), swapped);
    ASSERT_NO_FATAL_FAILURE(open());
    g_signal_emit_by_name(button("ResetToolOrder")->gobj(), "clicked");
    current()->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(Tools::read(defaults), defaults);
    EXPECT_FALSE(prefs->getBool(hidden, true));
}

TEST_F(ArrangeToolsTest, DragBothWaysWithPrivateSingleUsePayload)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString(Tools::PATH, "");
    ASSERT_NO_FATAL_FAILURE(open());
    auto old_source = controller(*row(0), GTK_TYPE_DRAG_SOURCE);
    ASSERT_TRUE(old_source);
    GdkContentProvider *stale = nullptr;
    g_signal_emit_by_name(old_source, "prepare", 0., 0., &stale);
    ASSERT_TRUE(stale);
    auto release_stale = scope_exit([&] { g_object_unref(stale); });
    current()->response(Gtk::ResponseType::CANCEL);
    ASSERT_NO_FATAL_FAILURE(open());
    auto drag = [&](int from, int to, bool after) {
        auto source = controller(*row(from), GTK_TYPE_DRAG_SOURCE);
        auto target = controller(*row(to), GTK_TYPE_DROP_TARGET);
        ASSERT_TRUE(source && target);
        GdkContentProvider *content = nullptr;
        g_signal_emit_by_name(source, "prepare", 0., 0., &content);
        ASSERT_TRUE(content);
        auto release = scope_exit([&] { g_object_unref(content); });
        gsize count = 0;
        auto types = gtk_drop_target_get_gtypes(GTK_DROP_TARGET(target), &count);
        ASSERT_EQ(count, 1u);
        ASSERT_NE(types[0], G_TYPE_STRING);
        GValue value = G_VALUE_INIT;
        g_value_init(&value, types[0]);
        auto unref = scope_exit([&] { g_value_unset(&value); });
        ASSERT_GT(row(to)->get_height(), 2);
        auto y = after ? row(to)->get_height() - 1.0 : 1.0;
        GdkDragAction action{};
        g_signal_emit_by_name(target, "motion", 1., y, &action);
        EXPECT_EQ(action, GDK_ACTION_MOVE);
        auto marker = after ? "below" : "above";
        EXPECT_TRUE(row(to)->has_css_class(marker));
        gboolean accepted = false;
        Glib::Value<Glib::ustring> foreign;
        foreign.init(G_TYPE_STRING);
        foreign.set("Node");
        g_signal_emit_by_name(target, "drop", foreign.gobj(), 1., y, &accepted);
        EXPECT_FALSE(accepted);
        ASSERT_TRUE(gdk_content_provider_get_value(stale, &value, nullptr));
        g_signal_emit_by_name(target, "drop", &value, 1., y, &accepted);
        EXPECT_FALSE(accepted);
        ASSERT_TRUE(gdk_content_provider_get_value(content, &value, nullptr));
        g_signal_emit_by_name(target, "drop", &value, 1., y, &accepted);
        EXPECT_TRUE(accepted);
        EXPECT_FALSE(row(to)->has_css_class(marker));
        g_signal_emit_by_name(target, "drop", &value, 1., y, &accepted);
        EXPECT_FALSE(accepted);
    };
    ASSERT_NO_FATAL_FAILURE(drag(0, 2, true));
    auto moved = defaults;
    std::rotate(moved.begin(), moved.begin() + 1, moved.begin() + 3);
    EXPECT_EQ(order(), moved);
    EXPECT_EQ(row(2), list->get_selected_row());
    ASSERT_NO_FATAL_FAILURE(drag(2, 0, false));
    EXPECT_EQ(order(), defaults);
    EXPECT_TRUE(prefs->getString(Tools::PATH).empty());
    ASSERT_NO_FATAL_FAILURE(drag(0, 2, true));
    current()->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(Tools::read(defaults), moved);
}

TEST_F(ArrangeToolsTest, DoesNotOverwriteAnOrderChangedWhileOpen)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString(Tools::PATH, "");
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_TRUE(button("MoveToolDown"));
    g_signal_emit_by_name(button("MoveToolDown")->gobj(), "clicked");
    ASSERT_NE(order(), defaults);
    auto external = defaults;
    std::swap(external[2], external[3]);
    ASSERT_TRUE(Tools::write(defaults, external));
    current()->response(Gtk::ResponseType::APPLY);
    EXPECT_TRUE(current());
    EXPECT_EQ(Tools::read(defaults), external);
}

} // namespace
} // namespace Inkscape::UI::Dialog
