// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <glibmm/main.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/window.h>

#include "desktop.h"
#include "document.h"
#include "inkscape.h"
#include "object/sp-item.h"
#include "selection.h"
#include "ui/dialog/preflight-window.h"
#include "ui/util.h"
#include "ui/widget/gtk-registry.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace Inkscape::UI::Dialog {
namespace {

Gtk::Window *visible_preflight()
{
    for (auto window : Gtk::Window::list_toplevels()) {
        if (window && window->get_visible() && window->get_name() == "PreflightWindow") return window;
    }
    return nullptr;
}

void settle()
{
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 20; ++i) {
        for (int n = 0; n < 30 && context->iteration(false); ++n) {}
        g_usleep(4000);
    }
}

void expect_in_view(Gtk::Widget &widget, int width, int height)
{
    auto child = GTK_WIDGET(widget.gobj());
    auto scroll = gtk_widget_get_ancestor(child, GTK_TYPE_SCROLLED_WINDOW);
    ASSERT_TRUE(scroll);
    ASSERT_TRUE(gtk_widget_get_mapped(child));
    graphene_rect_t box;
    ASSERT_TRUE(gtk_widget_compute_bounds(child, scroll, &box));
    EXPECT_GE(box.size.width, width);
    EXPECT_GE(box.size.height, height);
    EXPECT_GE(box.origin.x, 0);
    EXPECT_GE(box.origin.y, 0);
    EXPECT_LE(box.origin.x + box.size.width, gtk_widget_get_width(scroll) + 1);
    EXPECT_LE(box.origin.y + box.size.height, gtk_widget_get_height(scroll) + 1);
}

// Exercise actual GTK controls on an isolated desktop, without sending input.
TEST(PreflightWindowTest, RecheckSelectInvalidateAndClose)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    if (!Application::exists()) Application::create(false);
    gtk_init();
    Gtk::init_gtkmm_internals();
    UI::Widget::register_all();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='100'>"
        "<rect id='block' x='10' y='10' width='80' height='60' fill='#e31' stroke='#302' stroke-width='.1'/>"
        "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        show_preflight(desktop);
        EXPECT_EQ(visible_preflight(), window);
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("PreflightCounts"));
        auto summary = dynamic_cast<Gtk::Label *>(widget("PreflightSummary"));
        auto scale = dynamic_cast<Gtk::SpinButton *>(widget("PreflightScale"));
        auto ppi = dynamic_cast<Gtk::SpinButton *>(widget("PreflightPpi"));
        auto bleed = dynamic_cast<Gtk::CheckButton *>(widget("PreflightBleed"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto go = dynamic_cast<Gtk::Button *>(widget("PreflightGo"));
        ASSERT_TRUE(list && counts && summary && scale && ppi && recheck && go && bleed);
        EXPECT_DOUBLE_EQ(scale->get_value(), 100.);
        EXPECT_DOUBLE_EQ(ppi->get_value(), 150.);
        EXPECT_FALSE(counts->get_text().empty());
        EXPECT_FALSE(summary->get_text().empty());
        auto row = list->get_row_at_index(0);
        ASSERT_TRUE(row && row->get_activatable());
        auto check_layout = [&] {
            EXPECT_GE(window->get_width(), 600);
            EXPECT_GE(window->get_height(), 460);
            EXPECT_LE(window->get_height(), 800);
            expect_in_view(*summary, 250, 12);
            expect_in_view(*row, 250, 40);
            expect_in_view(*recheck, 55, 22);
        };
        check_layout();
        auto css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css, "#PreflightWindow { font-size: 125%; }");
        auto display = gtk_widget_get_display(GTK_WIDGET(window->gobj()));
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
        auto remove_style = scope_exit([&] {
            gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(css));
            g_object_unref(css);
        });
        settle();
        row = list->get_row_at_index(0);
        ASSERT_TRUE(row);
        check_layout();
        list->select_row(*row);
        EXPECT_TRUE(go->get_sensitive());
        g_signal_emit_by_name(list->gobj(), "row-activated", row->gobj());
        auto block = cast<SPItem>(doc->getObjectById("block"));
        ASSERT_TRUE(block);
        EXPECT_EQ(desktop.getSelection()->singleItem(), block);

        ASSERT_TRUE(scale->grab_focus());
        scale->set_value(50.);
        ppi->set_value(300.);
        EXPECT_FALSE(list->get_row_at_index(0));
        EXPECT_FALSE(go->get_sensitive());
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        EXPECT_EQ(window->get_focus(), recheck);
        ASSERT_TRUE(list->get_row_at_index(0));
        bleed->set_active(!bleed->get_active());
        EXPECT_FALSE(list->get_row_at_index(0));
        EXPECT_FALSE(go->get_sensitive());
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        ASSERT_TRUE(list->get_row_at_index(0));
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));

        block->setAttribute("fill", "#087");
        doc->ensureUpToDate();
        settle();
        EXPECT_FALSE(list->get_row_at_index(0));
        EXPECT_TRUE(counts->get_text().empty());
        EXPECT_FALSE(go->get_sensitive());
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        // The desktop can go away before the queued check runs.
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

} // namespace
} // namespace Inkscape::UI::Dialog
