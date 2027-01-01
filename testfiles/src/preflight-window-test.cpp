// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <algorithm>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <cairomm/context.h>
#include <cairomm/surface.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/entry.h>
#include <gtkmm/expander.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/textbuffer.h>
#include <gtkmm/textview.h>
#include <gtkmm/window.h>

#include "colors/cms/profile.h"
#include "colors/document-colors.h"
#include "desktop.h"
#include "desktop-test-application.h"
#include "document.h"
#include "inkscape.h"
#include "object/sp-item.h"
#include "preflight/report.h"
#include "preferences.h"
#include "selection.h"
#include "ui/dialog/ink-coverage-window.h"
#include "ui/dialog/preflight-limits.h"
#include "ui/dialog/preflight-window.h"
#include "ui/util.h"
#include "ui/widget/gtk-registry.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace Inkscape::UI::Dialog {
namespace {

void setup_window()
{
    static bool const ready = [] {
        init_desktop_test_application("PreflightWindowTest");
        UI::Widget::register_all();
        return true;
    }();
    (void)ready;
}

Gtk::Window *visible_preflight()
{
    for (auto window : Gtk::Window::list_toplevels()) {
        if (window && window->get_visible() && window->get_name() == "PreflightWindow") return window;
    }
    return nullptr;
}

Gtk::Window *visible_coverage()
{
    for (auto window : Gtk::Window::list_toplevels()) {
        if (window && window->get_visible() && window->get_name() == "InkCoverageWindow") return window;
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
    setup_window();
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
        auto margin = dynamic_cast<Gtk::SpinButton *>(widget("PreflightTextMargin"));
        auto bleed = dynamic_cast<Gtk::CheckButton *>(widget("PreflightBleed"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto go = dynamic_cast<Gtk::Button *>(widget("PreflightGo"));
        ASSERT_TRUE(list && counts && summary && scale && ppi && margin && recheck && go && bleed);
        EXPECT_TRUE(gtk_test_accessible_has_relation(GTK_ACCESSIBLE(recheck->gobj()),
                                                     GTK_ACCESSIBLE_RELATION_DESCRIBED_BY));
        EXPECT_DOUBLE_EQ(scale->get_value(), 100.);
        EXPECT_DOUBLE_EQ(ppi->get_value(), 150.);
        EXPECT_DOUBLE_EQ(margin->get_value(), 0.);
        EXPECT_EQ(margin->get_digits(), 2u);
        EXPECT_FALSE(margin->get_tooltip_text().empty());
        auto const labels = margin->list_mnemonic_labels();
        ASSERT_EQ(labels.size(), 1u);
        auto label = dynamic_cast<Gtk::Label *>(labels.front());
        ASSERT_TRUE(label);
        EXPECT_EQ(label->get_mnemonic_widget(), margin);
        EXPECT_NE(label->get_mnemonic_keyval(), GDK_KEY_VoidSymbol);
        EXPECT_FALSE(counts->get_text().empty());
        EXPECT_FALSE(summary->get_text().empty());
        auto row = list->get_row_at_index(0);
        ASSERT_TRUE(row && row->get_activatable());
        auto check_layout = [&] {
            EXPECT_GE(window->get_width(), 600);
            EXPECT_GE(window->get_height(), 460);
            EXPECT_LE(window->get_height(), 800);
            expect_in_view(*label, 85, 12);
            expect_in_view(*margin, 90, 22);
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
        EXPECT_TRUE(UI::contains_focus(*scale)); // A field being edited keeps the keyboard.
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

        list->select_row(*list->get_row_at_index(0));
        ASSERT_TRUE(go->grab_focus());
        block->setAttribute("fill", "#087");
        doc->ensureUpToDate();
        settle();
        EXPECT_EQ(window->get_focus(), recheck);
        EXPECT_FALSE(list->get_row_at_index(0));
        EXPECT_TRUE(counts->get_text().empty());
        EXPECT_FALSE(go->get_sensitive());
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        // The desktop can go away before the queued check runs.
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, PendingLimitsOnRecheck)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    Glib::ustring const prefix = "/extensions/org.inkscape.output.pdf.capypdf.";
    prefs->setBool(prefix + "usePageBleed", true);
    prefs->setDouble(prefix + "bleedTop", 5);
    // A 0.075 pt process stroke is just between two editable line limits.
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='100'>"
        "<path id='line' d='M10 50H110' fill='none' stroke='device-cmyk(0 0 0 1)' stroke-width='.1'/>"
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
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto scale = dynamic_cast<Gtk::SpinButton *>(widget("PreflightScale"));
        auto ppi = dynamic_cast<Gtk::SpinButton *>(widget("PreflightPpi"));
        auto type = dynamic_cast<Gtk::SpinButton *>(widget("PreflightType"));
        auto line = dynamic_cast<Gtk::SpinButton *>(widget("PreflightLine"));
        auto margin = dynamic_cast<Gtk::SpinButton *>(widget("PreflightTextMargin"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("PreflightCounts"));
        auto status = dynamic_cast<Gtk::Label *>(widget("PreflightStatus"));
        ASSERT_TRUE(scale && ppi && type && line && margin && recheck && list && counts && status);
        ASSERT_TRUE(list->get_row_at_index(0));
        auto check = [&] {
            g_signal_emit_by_name(recheck->gobj(), "clicked");
            settle();
        };
        auto reject = [&](Gtk::SpinButton &field, Glib::ustring const &bad, bool focus_out) {
            SCOPED_TRACE(field.get_name().raw());
            auto const previous = field.get_value();
            ASSERT_TRUE(field.grab_focus());
            field.set_text(bad);
            if (focus_out) field.update();
            auto const stale = status->get_text();
            check();
            EXPECT_TRUE(field.is_sensitive() && UI::contains_focus(field));
            EXPECT_EQ(field.get_text(), bad);
            EXPECT_DOUBLE_EQ(field.get_value(), previous);
            EXPECT_TRUE(list->get_row_at_index(0) == nullptr && counts->get_text().empty());
            EXPECT_TRUE(!status->get_text().empty() && status->get_text() != stale);
            EXPECT_TRUE(field.has_css_class("error"));
        };
        reject(*ppi, "", true);
        ppi->set_text("457");
        EXPECT_FALSE(ppi->has_css_class("error"));
        reject(*scale, "100001", false);
        scale->set_text("100");
        reject(*type, std::string(320, '9'), true);
        type->set_text("6");
        reject(*line, "0", false);
        reject(*line, "0.075", true);
        line->set_text("0.07");
        reject(*margin, "100000.01", true);
        reject(*margin, "0.001", true);
        margin->set_text("0.01");
        check();
        EXPECT_EQ(ppi->get_value_as_int(), 457);
        EXPECT_DOUBLE_EQ(line->get_value(), .07);
        EXPECT_DOUBLE_EQ(margin->get_value(), .01);
        EXPECT_FALSE(margin->has_css_class("error"));
        EXPECT_FALSE(counts->get_text().empty());
        EXPECT_FALSE(list->get_row_at_index(0));
        line->set_text("0.08");
        margin->set_text("100000");
        check();
        EXPECT_DOUBLE_EQ(margin->get_value(), 100000.);
        EXPECT_TRUE(list->get_row_at_index(0));
        EXPECT_FALSE(list->get_row_at_index(1));
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_TRUE(prefs->getBool(prefix + "usePageBleed", false));
        EXPECT_DOUBLE_EQ(prefs->getDouble(prefix + "bleedTop"), 5);
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, InkCoverageSamplesOverprintsAndHonoursThePreflightLimit)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK"
             xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="300" height="144">
          <defs><linearGradient id="foil" inkscape:swatch="solid" proof:ink="Foil" proof:ink-tint="1"
            proof:ink-alternate="device-cmyk(1 0 0 0)"><stop stop-color="device-cmyk(1 0 0 0)"/></linearGradient></defs>
          <rect id="paper" width="300" height="144" fill="device-cmyk(1 .8 .7 0)"/>
          <rect x="8" y="4" width="32" height="24" fill="url(#foil)" proof:overprint="fill"/>
          <rect x="48" y="8" width="128" height="20" fill="device-cmyk(0 0 0 .5)" proof:overprint="fill"/>
          <rect id="high" x="256" y="8" width="16" height="20" fill="device-cmyk(0 0 0 .5001)" proof:overprint="fill"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto selected = cast<SPItem>(doc->getObjectById("high"));
        desktop.getSelection()->set(selected);
        doc->setModifiedSinceSave(false);
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        show_preflight(desktop);
        settle();
        auto preflight = visible_preflight();
        ASSERT_TRUE(preflight);
        auto source = dynamic_cast<Gtk::SpinButton *>(UI::find_widget_by_name(*preflight, "PreflightCmykLimit", true));
        auto open = dynamic_cast<Gtk::Button *>(UI::find_widget_by_name(*preflight, "PreflightCoverage", true));
        ASSERT_TRUE(source && open);
        auto click = [](Gtk::Button &button) { g_signal_emit_by_name(button.gobj(), "clicked"); };
        source->set_text("300x");
        click(*open);
        EXPECT_TRUE(source->has_css_class("error"));
        EXPECT_FALSE(visible_coverage());
        source->set_text("300");
        click(*open);
        settle();
        auto window = visible_coverage();
        ASSERT_TRUE(window);
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
        auto page = dynamic_cast<Gtk::Entry *>(widget("CoveragePage"));
        auto ppi = dynamic_cast<Gtk::Entry *>(widget("CoveragePpi"));
        auto limit = dynamic_cast<Gtk::Entry *>(widget("CoverageLimit"));
        auto measure = dynamic_cast<Gtk::Button *>(widget("CoverageMeasure"));
        auto locate = dynamic_cast<Gtk::Button *>(widget("CoverageLocate"));
        auto peak = dynamic_cast<Gtk::Label *>(widget("CoveragePeak"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("CoverageCounts"));
        auto amounts = dynamic_cast<Gtk::Label *>(widget("CoverageAmounts"));
        auto status = dynamic_cast<Gtk::Label *>(widget("CoverageStatus"));
        ASSERT_TRUE(page && ppi && limit && measure && locate && peak && counts && amounts && status);
        auto wait = [&] {
            for (int i = 0; i < 24 && measure->get_label() == "_Stop"; ++i) settle();
            EXPECT_EQ(measure->get_label(), "_Measure") << status->get_text();
        };
        for (auto entry : {page, ppi, limit}) EXPECT_FALSE(entry->list_mnemonic_labels().empty());
        wait();
        EXPECT_EQ(limit->get_text(), "300");
        EXPECT_NE(peak->get_text().raw().find("300.01%"), std::string::npos) << status->get_text();
        EXPECT_NE(amounts->get_text().raw().find("(256, 8)"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("50.01%"), std::string::npos);
        EXPECT_NE(counts->get_text().raw().find("43200"), std::string::npos);
        EXPECT_NE(status->get_text().raw().find("320 measured"), std::string::npos) << status->get_text();
        EXPECT_FALSE(locate->get_sensitive()); // No canvas on this desktop.
        show_ink_coverage(desktop);
        EXPECT_EQ(window, visible_coverage());
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_FALSE(doc->isModifiedSinceSave());
        EXPECT_EQ(desktop.getSelection()->singleItem(), selected);

        auto layer = dynamic_cast<Gtk::DropDown *>(widget("CoverageLayer"));
        auto map = widget("CoverageMap");
        auto legend = dynamic_cast<Gtk::Label *>(widget("CoverageLegend"));
        ASSERT_TRUE(layer && map && legend);
        settle();
        ASSERT_TRUE(map->get_focusable() && map->get_mapped());
        EXPECT_FALSE(layer->list_mnemonic_labels().empty());
        ASSERT_EQ(layer->get_model()->get_n_items(), 6u);
        EXPECT_NE(legend->get_text().raw().find("Assign a CMYK profile"), std::string::npos);
        EXPECT_EQ(layer->get_selected(), 0u);
        EXPECT_NE(legend->get_text().raw().find("Red stripes"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("Above limit"), std::string::npos);
        auto const map_height = map->get_height();

        auto key = [map](guint code, GdkModifierType mods = static_cast<GdkModifierType>(0)) {
            auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(map->gobj()));
            auto cleanup = scope_exit([&] { g_object_unref(controllers); });
            for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
                auto controller = g_list_model_get_item(controllers, i);
                auto unref = scope_exit([&] { g_object_unref(controller); });
                if (!GTK_IS_EVENT_CONTROLLER_KEY(controller)) continue;
                gboolean handled = false;
                g_signal_emit_by_name(controller, "key-pressed", code, 0u, mods, &handled);
                if (handled) return true;
            }
            return false;
        };
        map->grab_focus();
        EXPECT_TRUE(key(GDK_KEY_Left));
        EXPECT_NE(amounts->get_text().raw().find("(255, 8)"), std::string::npos);
        EXPECT_EQ(amounts->get_text().raw().find("Above limit"), std::string::npos);
        EXPECT_TRUE(key(GDK_KEY_Right, GDK_SHIFT_MASK));
        EXPECT_NE(amounts->get_text().raw().find("(265, 8)"), std::string::npos);
        EXPECT_FALSE(key(GDK_KEY_Left, GDK_CONTROL_MASK));
        layer->set_selected(5);
        EXPECT_NE(peak->get_text().raw().find("Foil"), std::string::npos);
        EXPECT_NE(peak->get_text().raw().find("100%"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("(265, 8)"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("Foil · 0%"), std::string::npos);
        EXPECT_TRUE(key(GDK_KEY_Home));
        EXPECT_NE(amounts->get_text().raw().find("(8, 4)"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("CMYK 250%"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("Foil · 100%"), std::string::npos);
        EXPECT_EQ(legend->get_text().raw().find("Red stripes"), std::string::npos);
        settle();
        EXPECT_EQ(map->get_height(), map_height);
        layer->set_selected(4);
        EXPECT_NE(peak->get_text().raw().find("50.01%"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("(8, 4)"), std::string::npos);
        EXPECT_EQ(amounts->get_text().raw().find("Foil"), std::string::npos);
        EXPECT_TRUE(key(GDK_KEY_Home));
        EXPECT_NE(amounts->get_text().raw().find("(256, 8)"), std::string::npos);
        layer->set_selected(0);
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_FALSE(doc->isModifiedSinceSave());
        EXPECT_EQ(desktop.getSelection()->singleItem(), selected);
        page->set_text("2");
        EXPECT_FALSE(map->get_mapped());
        EXPECT_TRUE(peak->get_text().empty() && counts->get_text().empty() && amounts->get_text().empty());
        click(*measure);
        EXPECT_TRUE(page->has_css_class("error"));
        page->set_text("1ppi");
        click(*measure);
        EXPECT_TRUE(page->has_css_class("error"));
        page->set_text("2 - 1");
        ppi->set_text("1.2");
        click(*measure);
        EXPECT_TRUE(ppi->has_css_class("error"));
        EXPECT_EQ(page->get_text(), "1");
        ppi->set_text("1200");
        limit->set_text("200pt");
        click(*measure);
        EXPECT_TRUE(limit->has_css_class("error"));
        limit->set_text("1 / 0");
        click(*measure);
        EXPECT_TRUE(limit->has_css_class("error"));
        limit->set_text("401");
        click(*measure);
        EXPECT_TRUE(limit->has_css_class("error"));
        limit->set_text("0");
        click(*measure);
        click(*measure);
        settle();
        EXPECT_TRUE(peak->get_text().empty());
        EXPECT_NE(status->get_text().raw().find("stopped"), std::string::npos);

        ppi->set_text("24ppi * 2");
        limit->set_text("100% - 100");
        g_signal_emit_by_name(ppi->gobj(), "activate");
        wait();
        EXPECT_EQ(ppi->get_text(), "48");
        EXPECT_EQ(limit->get_text(), "0");
        EXPECT_NE(status->get_text().raw().find("No process limit"), std::string::npos);
        EXPECT_NE(amounts->get_text().raw().find("(128, 4)"), std::string::npos);
        EXPECT_EQ(source->get_text(), "300");
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_FALSE(doc->isModifiedSinceSave());

        selected->getRepr()->setAttribute("fill", "device-cmyk(0 0 0 0)");
        doc->ensureUpToDate();
        settle();
        EXPECT_TRUE(peak->get_text().empty());
        EXPECT_NE(status->get_text().raw().find("changed"), std::string::npos);
        click(*open);
        wait();
        EXPECT_EQ(window, visible_coverage());
        EXPECT_NE(peak->get_text().raw().find("300%"), std::string::npos);
        EXPECT_NE(status->get_text().raw().find("0 measured"), std::string::npos);
        click(*measure);
        limit->set_text("200");
        settle();
        EXPECT_TRUE(peak->get_text().empty() && counts->get_text().empty());
        click(*measure);
    }
    settle();
    EXPECT_FALSE(visible_coverage());
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, InkCoverageShowsProcessColorsWithoutChangingPlates)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK"
             xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="240" height="120">
          <defs><linearGradient id="foil" inkscape:swatch="solid" proof:ink="Foil" proof:ink-tint="1"
            proof:ink-alternate="device-cmyk(1 0 0 0)"><stop stop-color="device-cmyk(1 0 0 0)"/></linearGradient></defs>
          <rect width="240" height="120" fill="device-cmyk(0 0 1 0)"/>
          <rect x="60" width="120" height="120" opacity=".5" fill="device-cmyk(0 0 0 1)"/>
          <rect x="12" y="12" width="36" height="36" fill="url(#foil)"/>
          <rect x="192" y="12" width="36" height="36" fill="#00ff00"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const press = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(press);
    ASSERT_TRUE(Colors::DocumentColors::assign(doc.get(), Colors::Space::Type::CMYK, press,
                                               Colors::RenderingIntent::RELATIVE_COLORIMETRIC).empty());
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    doc->setModifiedSinceSave(false);
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    show_ink_coverage(desktop, 80);
    auto window = visible_coverage();
    ASSERT_TRUE(window);
    auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
    auto layer = dynamic_cast<Gtk::DropDown *>(widget("CoverageLayer"));
    auto peak = dynamic_cast<Gtk::Label *>(widget("CoveragePeak"));
    auto legend = dynamic_cast<Gtk::Label *>(widget("CoverageLegend"));
    auto amounts = dynamic_cast<Gtk::Label *>(widget("CoverageAmounts"));
    auto measure = dynamic_cast<Gtk::Button *>(widget("CoverageMeasure"));
    auto map = widget("CoverageMap");
    ASSERT_TRUE(layer && peak && legend && amounts && measure && map);
    for (int i = 0; i < 24 && measure->get_label() == "_Stop"; ++i) settle();
    ASSERT_TRUE(layer->get_model());
    ASSERT_EQ(layer->get_model()->get_n_items(), 7u) << legend->get_text();
    EXPECT_EQ(layer->get_selected(), 0u);
    settle();
    auto const map_height = map->get_height();
    auto const max = peak->get_text();
    EXPECT_NE(legend->get_text().raw().find("Red stripes"), std::string::npos);
    layer->set_selected(6);
    settle();
    EXPECT_EQ(peak->get_text(), max);
    EXPECT_EQ(map->get_height(), map_height);
    EXPECT_NE(legend->get_text().raw().find(press->getName()), std::string::npos) << legend->get_text();
    EXPECT_NE(legend->get_text().raw().find("Spot plates are hidden"), std::string::npos);
    EXPECT_EQ(legend->get_text().raw().find("Red stripes"), std::string::npos);
    EXPECT_NE(legend->get_text().raw().find("Yellow hatching"), std::string::npos);
    // Read the middle of the rendered map, away from the initial peak cursor.
    auto paintable = gtk_widget_paintable_new(GTK_WIDGET(map->gobj()));
    auto release = scope_exit([&] { g_object_unref(paintable); });
    auto snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, map->get_width(), map->get_height());
    auto node = gtk_snapshot_free_to_node(snapshot);
    ASSERT_TRUE(node);
    auto surface = Cairo::ImageSurface::create(Cairo::Surface::Format::RGB24, map->get_width(), map->get_height());
    auto cr = Cairo::Context::create(surface);
    gsk_render_node_draw(node, cr->cobj());
    gsk_render_node_unref(node);
    surface->flush();
    auto row = reinterpret_cast<std::uint32_t const *>(surface->get_data() + (map->get_height() / 2) * surface->get_stride());
    auto color = row[map->get_width() / 2];
    EXPECT_NEAR(int((color >> 16) & 255), 149, 3);
    EXPECT_NEAR(int((color >> 8) & 255), 144, 3);
    EXPECT_NEAR(int(color & 255), 90, 3);
    auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(map->gobj()));
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_GESTURE_CLICK(controller)) {
            g_signal_emit_by_name(controller, "pressed", 1, map->get_width() / 2., map->get_height() / 2.);
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    if (auto path = g_getenv("PROOF_TEST_INK_PREVIEW")) {
        settle();
        auto win = gtk_widget_paintable_new(GTK_WIDGET(window->gobj()));
        auto snap = gtk_snapshot_new();
        gdk_paintable_snapshot(win, snap, window->get_width(), window->get_height());
        auto root = gtk_snapshot_free_to_node(snap);
        ASSERT_TRUE(root);
        auto output = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window->gobj())), root, nullptr);
        ASSERT_TRUE(output);
        EXPECT_TRUE(gdk_texture_save_to_png(output, path));
        g_object_unref(output);
        gsk_render_node_unref(root);
        g_object_unref(win);
    }
    auto const reading = amounts->get_text();
    EXPECT_NE(reading.raw().find("Y 50%    K 50%"), std::string::npos) << reading;
    EXPECT_NE(reading.raw().find("Above limit"), std::string::npos);
    layer->set_selected(0);
    auto const combined = amounts->get_text();
    EXPECT_EQ(combined.raw(), reading.raw());
    EXPECT_NE(legend->get_text().raw().find("Red stripes"), std::string::npos);
    EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_FALSE(doc->isModifiedSinceSave());
    ASSERT_TRUE(Colors::DocumentColors::assign(doc.get(), Colors::Space::Type::CMYK, {},
                                               Colors::RenderingIntent::RELATIVE_COLORIMETRIC).empty());
    settle();
    EXPECT_FALSE(map->get_mapped());
    window->close();
    settle();
    EXPECT_FALSE(visible_coverage());
}

TEST(PreflightWindowTest, InkCoverageEstimatesSourceGradientStepsPerPage)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:proof="urn:x-proof:document:1"
             width="200mm" height="30mm" viewBox="0 0 200 30" proof:color-mode="CMYK">
          <defs>
          <view viewBox="0 0 200 30"/>
          <view viewBox="220 0 200 30"/>
          <linearGradient id="sky">
            <stop stop-color="device-cmyk(0 0 0 0)"/>
            <stop offset="1" stop-color="device-cmyk(.1 0 0 0)"/>
          </linearGradient>
          <linearGradient id="returning">
            <stop stop-color="device-cmyk(0 0 0 0)"/>
            <stop offset=".5" stop-color="device-cmyk(0 0 .2 0)"/>
            <stop offset="1" stop-color="device-cmyk(0 0 0 0)"/>
          </linearGradient></defs>
          <rect width="100" height="15" fill="url(#sky)"/>
          <rect y="15" width="100" height="15" fill="url(#returning)"/>
          <rect x="230" width="10" height="10" fill="device-cmyk(0 0 0 1)"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    doc->setModifiedSinceSave(false);
    show_ink_coverage(desktop);
    auto window = visible_coverage();
    ASSERT_TRUE(window);
    auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
    auto page = dynamic_cast<Gtk::Entry *>(widget("CoveragePage"));
    auto steps = dynamic_cast<Gtk::Expander *>(widget("CoverageSteps"));
    auto measure = dynamic_cast<Gtk::Button *>(widget("CoverageMeasure"));
    auto status = dynamic_cast<Gtk::Label *>(widget("CoverageStatus"));
    auto counts = dynamic_cast<Gtk::Label *>(widget("CoverageCounts"));
    ASSERT_TRUE(page && steps && measure && status && counts);
    // Opening the window follows the selected page, which can be the second.
    page->set_text("1");
    g_signal_emit_by_name(page->gobj(), "activate");
    for (int i = 0; i < 24 && measure->get_label() == "_Stop"; ++i) settle();
    EXPECT_TRUE(steps->get_visible()) << page->get_text() << " " << status->get_text() << " " << counts->get_text();
    EXPECT_FALSE(steps->get_expanded());
    steps->set_expanded(true);
    settle();
    auto details = dynamic_cast<Gtk::Label *>(widget("CoverageStepDetails"));
    ASSERT_TRUE(details);
    auto const text = details->get_text().raw();
    for (auto phrase : {"8 bits", "sky", "100.00 mm", "Cyan", "26 bands", "3.92 mm", "returning",
                        "3 stops", "Yellow", "101 bands", "1.96 mm near 50.0%"}) {
        EXPECT_NE(text.find(phrase), std::string::npos) << text;
    }
    page->set_text("2");
    g_signal_emit_by_name(page->gobj(), "activate");
    for (int i = 0; i < 24 && measure->get_label() == "_Stop"; ++i) settle();
    EXPECT_NE(counts->get_text().raw().find("Page 2 "), std::string::npos) << status->get_text();
    EXPECT_FALSE(steps->get_visible());
    EXPECT_TRUE(details->get_text().empty());
    EXPECT_FALSE(doc->isModifiedSinceSave());
    window->close();
    settle();
}

TEST(PreflightWindowTest, InkCoverageReportsPageRelativeSamplesAndIncompleteAreas)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:proof="urn:x-proof:document:1"
             width="128" height="72" viewBox="0 0 64 36" proof:color-mode="CMYK">
          <sodipodi:namedview>
            <inkscape:page x="0" y="0" width="64" height="36"/>
            <inkscape:page x="80" y="8" width="40" height="24"/>
          </sodipodi:namedview>
          <rect width="64" height="36" fill="device-cmyk(1 1 1 1)"/>
          <rect x="84" y="12" width="24" height="12" fill="device-cmyk(0 .2 0 .4)"/>
          <rect x="110" y="18" width="4" height="4" fill="#0f0"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    show_ink_coverage(desktop, 60);
    auto window = visible_coverage();
    ASSERT_TRUE(window);
    auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
    auto page = dynamic_cast<Gtk::Entry *>(widget("CoveragePage"));
    auto peak = dynamic_cast<Gtk::Label *>(widget("CoveragePeak"));
    auto amounts = dynamic_cast<Gtk::Label *>(widget("CoverageAmounts"));
    auto status = dynamic_cast<Gtk::Label *>(widget("CoverageStatus"));
    auto measure = dynamic_cast<Gtk::Button *>(widget("CoverageMeasure"));
    ASSERT_TRUE(page && peak && amounts && status && measure);
    page->set_text("2"); // Supersede the pending first page before it is delivered.
    g_signal_emit_by_name(page->gobj(), "activate");
    for (int i = 0; i < 24 && measure->get_label() == "_Stop"; ++i) settle();
    EXPECT_NE(peak->get_text().raw().find("60%"), std::string::npos) << status->get_text();
    EXPECT_NE(amounts->get_text().raw().find("(8, 8)"), std::string::npos);
    EXPECT_NE(status->get_text().raw().find("0 measured"), std::string::npos);
    EXPECT_NE(status->get_text().raw().find("Unassessed"), std::string::npos);
    settle();
    auto map = widget("CoverageMap");
    ASSERT_TRUE(map && map->get_mapped());
    auto const height = map->get_height();
    // A click near the centre of the unassessed 8 by 8 patch on page 2.
    auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(map->gobj()));
    auto const scale = std::min((map->get_width() - 22.) / 80, (height - 22.) / 48);
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_GESTURE_CLICK(controller)) {
            g_signal_emit_by_name(controller, "pressed", 1, map->get_width() / 2. + 24 * scale, height / 2.);
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    settle();
    EXPECT_NE(amounts->get_text().raw().find("Unassessed"), std::string::npos) << amounts->get_text();
    EXPECT_EQ(amounts->get_text().raw().find("%"), std::string::npos);
    EXPECT_EQ(map->get_height(), height);
    window->close();
    settle();
    EXPECT_FALSE(visible_coverage());
}

TEST(PreflightWindowTest, InkCoverageDoesNotGuessRgbOrUnassessedValues)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    for (bool cmyk : {false, true}) {
        auto markup = std::string(R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="40"
                xmlns:proof="urn:x-proof:document:1")svg") + (cmyk ? " proof:color-mode=\"CMYK\"" : "") +
            R"svg(><rect width="100" height="40" fill="#0f0"/></svg>)svg";
        auto doc = SPDocument::createNewDocFromMem(std::string_view(markup));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        show_ink_coverage(desktop);
        settle();
        auto window = visible_coverage();
        ASSERT_TRUE(window);
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
        auto peak = dynamic_cast<Gtk::Label *>(widget("CoveragePeak"));
        auto status = dynamic_cast<Gtk::Label *>(widget("CoverageStatus"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("CoverageCounts"));
        auto measure = dynamic_cast<Gtk::Button *>(widget("CoverageMeasure"));
        ASSERT_TRUE(peak && status && counts && measure);
        for (int i = 0; i < 24 && measure->get_label() == "_Stop"; ++i) settle();
        EXPECT_TRUE(peak->get_text().empty());
        EXPECT_NE(status->get_text().raw().find(cmyk ? "No CMYK samples" : "RGB"), std::string::npos)
            << status->get_text();
        if (cmyk) EXPECT_NE(counts->get_text().raw().find("4000 unassessed"), std::string::npos);
        else EXPECT_TRUE(counts->get_text().empty());
        window->close();
        settle();
        EXPECT_FALSE(visible_coverage());
    }
}

TEST(PreflightWindowTest, CmykLimitChecksTheSourceAndKeepsTheDrawing)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" width="240" height="120">
          <rect id="rich" x="8" y="8" width="50" height="50" fill="device-cmyk(1 .9 .8 .7)" opacity="0.5"/>
          <rect id="safe" x="72" y="8" width="50" height="50" fill="device-cmyk(1 1 1 0)"/>
        </svg>)svg"));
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
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto limit = dynamic_cast<Gtk::SpinButton *>(widget("PreflightCmykLimit"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("PreflightCounts"));
        auto status = dynamic_cast<Gtk::Label *>(widget("PreflightStatus"));
        ASSERT_TRUE(limit && recheck && list && counts && status);
        EXPECT_EQ(limit->get_value(), 0);
        EXPECT_FALSE(limit->list_mnemonic_labels().empty());
        EXPECT_FALSE(list->get_row_at_index(0));
        auto check = [&](char const *input) {
            limit->set_text(input);
            EXPECT_TRUE(counts->get_text().empty());
            EXPECT_FALSE(list->get_row_at_index(0));
            g_signal_emit_by_name(recheck->gobj(), "clicked");
            settle();
        };
        check("300");
        auto row = list->get_row_at_index(0);
        ASSERT_TRUE(row && row->get_activatable());
        EXPECT_FALSE(list->get_row_at_index(1));
        g_signal_emit_by_name(list->gobj(), "row-activated", row->gobj());
        EXPECT_EQ(desktop.getSelection()->singleItem(), doc->getObjectById("rich"));
        check("401");
        EXPECT_TRUE(counts->get_text().empty() && limit->has_css_class("error"));
        EXPECT_EQ(limit->get_text(), "401");
        EXPECT_EQ(limit->get_value(), 300);
        EXPECT_NE(status->get_text().raw().find("400"), std::string::npos);
        check("340");
        EXPECT_FALSE(counts->get_text().empty() || limit->has_css_class("error") || list->get_row_at_index(0));
        check("0");
        EXPECT_FALSE(counts->get_text().empty() || list->get_row_at_index(0));
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, TextMarginUsesFinalSizeAndCanBeDisabled)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    // The live letter is about 5 mm from trim. An outline lies even closer.
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" width="240" height="120">
          <g fill="device-cmyk(0 0 0 1)">
            <path id="outline" d="M2 20h3v4h3v-4h3v12H8v-5H5v5H2Z"/>
            <text id="letter" x="16" y="66" font-size="20" font-family="sans-serif">H</text>
          </g>
        </svg>)svg"));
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
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto scale = dynamic_cast<Gtk::SpinButton *>(widget("PreflightScale"));
        auto margin = dynamic_cast<Gtk::SpinButton *>(widget("PreflightTextMargin"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("PreflightCounts"));
        ASSERT_TRUE(scale && margin && recheck && list && counts);
        EXPECT_FALSE(list->get_row_at_index(0));
        auto check = [&] {
            EXPECT_TRUE(counts->get_text().empty());
            EXPECT_FALSE(list->get_row_at_index(0));
            g_signal_emit_by_name(recheck->gobj(), "clicked");
            settle();
            EXPECT_FALSE(counts->get_text().empty());
        };
        margin->set_text("6");
        check();
        auto row = list->get_row_at_index(0);
        ASSERT_TRUE(row && row->get_activatable());
        EXPECT_FALSE(list->get_row_at_index(1));
        g_signal_emit_by_name(list->gobj(), "row-activated", row->gobj());
        EXPECT_EQ(desktop.getSelection()->singleItem(), doc->getObjectById("letter"));
        scale->set_value(200);
        check();
        EXPECT_FALSE(list->get_row_at_index(0));
        scale->set_value(100);
        check();
        EXPECT_TRUE(list->get_row_at_index(0));
        margin->set_text("0");
        check();
        EXPECT_DOUBLE_EQ(margin->get_value(), 0.);
        EXPECT_FALSE(list->get_row_at_index(0));
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, SourceInkListKeepsNamesAndClearsWhenStale)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             xmlns:proof="urn:x-proof:document:1" width="100" height="100" viewBox="0 0 100 100">
          <defs>
            <view id="one" viewBox="0 0 100 100"/>
            <view id="two" viewBox="120 0 100 100"/>
            <view id="three" viewBox="240 0 100 100"/>
            <linearGradient id="a" inkscape:swatch="solid" proof:ink="A" proof:ink-alternate="#ff0000">
              <stop offset="0" stop-color="#ff0000"/>
            </linearGradient>
            <linearGradient id="b" inkscape:swatch="solid" proof:ink="B" proof:ink-alternate="#0000ff">
              <stop offset="0" stop-color="#0000ff"/>
            </linearGradient>
          </defs>
          <g id="art">
            <rect x="140" y="50" width="20" height="20" fill="url(#b)"/>
            <rect x="20" y="20" width="20" height="20" fill="url(#a)"/>
            <rect x="140" y="20" width="20" height="20" fill="url(#a)"/>
            <rect x="260" y="20" width="20" height="20" fill="url(#a)"/>
          </g>
        </svg>)svg"));
    ASSERT_TRUE(doc && doc->getObjectById("a") && doc->getObjectById("b") && doc->getObjectById("art"));
    std::string const long_name(420, 'X');
    // The ink table rejects ASCII controls. A Unicode line separator is a valid
    // part of a name and must still occupy a single row in the inventory.
    doc->getObjectById("a")->getRepr()->setAttribute("proof:ink", "  Ink <b> & \"Q\"\u2028line\\u2028  ");
    doc->getObjectById("b")->getRepr()->setAttribute("proof:ink", long_name.c_str());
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
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto inks = dynamic_cast<Gtk::Expander *>(widget("PreflightSpotInks"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto scale = dynamic_cast<Gtk::SpinButton *>(widget("PreflightScale"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        ASSERT_TRUE(inks && list && scale && recheck);
        EXPECT_TRUE(inks->get_visible() && inks->get_use_underline());
        EXPECT_FALSE(inks->get_expanded());
        EXPECT_FALSE(list->get_row_at_index(0));
        auto const width = window->get_width();
        inks->set_expanded(true);
        settle();
        auto view = dynamic_cast<Gtk::TextView *>(widget("PreflightSpotInkList"));
        ASSERT_TRUE(view);
        EXPECT_FALSE(view->get_editable() || view->get_accepts_tab());
        EXPECT_EQ(view->get_wrap_mode(), Gtk::WrapMode::WORD_CHAR);
        EXPECT_EQ(window->get_width(), width);
        expect_in_view(*view, 250, 40);
        auto buffer = view->get_buffer();
        auto const text = buffer->get_text().raw();
        EXPECT_EQ(buffer->get_line_count(), 2);
        auto const split = text.find('\n');
        ASSERT_NE(split, std::string::npos);
        EXPECT_EQ(text.find(R"ink("  Ink <b> & \"Q\"\u2028line\\u2028  ")ink"), 0u);
        EXPECT_LT(text.find("1–3"), split);
        EXPECT_EQ(text.find(long_name), split + 2);
        EXPECT_NE(text.find('2', split), std::string::npos);
        buffer->select_range(buffer->begin(), buffer->end());
        EXPECT_TRUE(buffer->get_has_selection());

        scale->set_value(125);
        EXPECT_FALSE(inks->get_visible());
        EXPECT_TRUE(buffer->get_text().empty());
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        EXPECT_TRUE(inks->get_visible());
        EXPECT_EQ(buffer->get_text().raw(), text);
        EXPECT_FALSE(list->get_row_at_index(0));
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));

        // With no findings the only results are the selectable ink names.
        // Editing an ink while reading the list must leave a useful keyboard target.
        ASSERT_TRUE(view->grab_focus());
        buffer->select_range(buffer->begin(), buffer->end());
        doc->getObjectById("b")->getRepr()->setAttribute("proof:ink", "Renamed ink");
        doc->ensureUpToDate();
        settle();
        EXPECT_FALSE(inks->get_visible() || buffer->get_has_selection());
        EXPECT_TRUE(buffer->get_text().empty());
        EXPECT_EQ(window->get_focus(), recheck);
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        EXPECT_TRUE(inks->get_visible());
        EXPECT_NE(buffer->get_text().raw().find("Renamed ink"), std::string::npos);
        EXPECT_EQ(buffer->get_text().raw().find(long_name), std::string::npos);
        doc->getObjectById("art")->setAttribute("style", "display:none");
        doc->ensureUpToDate();
        settle();
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        EXPECT_FALSE(inks->get_visible());
        EXPECT_TRUE(buffer->get_text().empty());
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, SavedCustomBleedIsAReadOnlyChoice)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    Glib::ustring const prefix = "/extensions/org.inkscape.output.pdf.capypdf.";
    prefs->setString(prefix + "textToPath", "embed");
    prefs->setBool(prefix + "usePageBleed", false);
    prefs->setDouble(prefix + "bleedTop", 3);
    prefs->setDouble(prefix + "bleedRight", 6);
    prefs->setDouble(prefix + "bleedBottom", 9);
    prefs->setDouble(prefix + "bleedLeft", 12);
    // Only the custom plan includes the two RGB objects. Only the trim
    // plan leaves the process fill crossing an edge without bleed.
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             width="120" height="100" viewBox="0 0 120 100">
          <defs><view id="page" viewBox="0 0 120 100" inkscape:bleed="4"/></defs>
          <rect id="left" x="-14" y="30" width="4" height="10" fill="red"/>
          <rect id="right" x="125" y="30" width="2" height="10" fill="blue"/>
          <rect id="edge" x="-2" y="8" width="16" height="10" fill="device-cmyk(0 0 0 1)"/>
        </svg>)svg"));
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
        auto widget = [&](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto document = dynamic_cast<Gtk::CheckButton *>(widget("PreflightBleed"));
        auto custom = dynamic_cast<Gtk::CheckButton *>(widget("PreflightCustomBleed"));
        auto trim = dynamic_cast<Gtk::CheckButton *>(widget("PreflightTrimOnly"));
        auto amounts = dynamic_cast<Gtk::Label *>(widget("PreflightBleedAmounts"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        ASSERT_TRUE(document && custom && trim && amounts && recheck && list);
        EXPECT_TRUE(custom->get_active());
        EXPECT_FALSE(document->get_active() || trim->get_active());
        EXPECT_TRUE(amounts->get_text().find("12") != Glib::ustring::npos);
        EXPECT_TRUE(list->get_row_at_index(1));
        EXPECT_FALSE(list->get_row_at_index(2));
        auto compare = [&](Gtk::CheckButton &choice, int rows) {
            choice.set_active(true);
            EXPECT_FALSE(list->get_row_at_index(0));
            g_signal_emit_by_name(recheck->gobj(), "clicked");
            settle();
            EXPECT_TRUE(choice.get_active());
            if (rows) EXPECT_TRUE(list->get_row_at_index(rows - 1));
            EXPECT_FALSE(list->get_row_at_index(rows));
            EXPECT_FALSE(prefs->getBool(prefix + "usePageBleed", true));
            EXPECT_DOUBLE_EQ(prefs->getDouble(prefix + "bleedLeft"), 12);
            EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        };
        compare(*document, 0);
        compare(*trim, 1);
        compare(*custom, 2);

        // The PDF under a LaTeX overlay always keeps the document bleed.
        window->close();
        settle();
        prefs->setString(prefix + "textToPath", "LaTeX");
        show_preflight(desktop);
        settle();
        window = visible_preflight();
        ASSERT_TRUE(window);
        document = dynamic_cast<Gtk::CheckButton *>(widget("PreflightBleed"));
        ASSERT_TRUE(document);
        EXPECT_TRUE(document->get_active());
        EXPECT_FALSE(widget("PreflightCustomBleed"));
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

/// The objects of a report's findings in order, or only of those with one severity.
std::vector<std::string> objects(Preflight::Report const &report, std::optional<Preflight::Severity> only = {})
{
    std::vector<std::string> ids;
    for (auto const &finding : report.findings) {
        if (!only || finding.severity == *only) ids.push_back(finding.object);
    }
    return ids;
}

/// What the list shows at once, starting at a multiple of 50.
std::vector<std::string> page_of(std::vector<std::string> const &ids, std::size_t start)
{
    return {ids.begin() + std::min(start, ids.size()), ids.begin() + std::min(start + 50, ids.size())};
}

/// The objects named by the rows that are listed now.
std::vector<std::string> listed(Gtk::ListBox &list)
{
    std::vector<std::string> ids;
    for (int i = 0; auto row = list.get_row_at_index(i); ++i) {
        auto box = row->get_child();
        auto title = box ? dynamic_cast<Gtk::Label *>(box->get_first_child()) : nullptr;
        std::string const text = title ? title->get_text().raw() : std::string();
        ids.push_back(text.substr(text.rfind('#') + 1));
    }
    return ids;
}

/// A named controller of the window, which keeps its own reference to it.
GtkEventController *window_controller(Gtk::Window &window, char const *name)
{
    auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(window.gobj()));
    GtkEventController *found = nullptr;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto item = GTK_EVENT_CONTROLLER(g_list_model_get_item(controllers, i));
        if (!g_strcmp0(gtk_event_controller_get_name(item), name)) found = item;
        g_object_unref(item);
    }
    g_object_unref(controllers);
    return found;
}

TEST(PreflightWindowTest, FindingDetailsKeepFullCloneAndSourceAndClearOnChange)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/extensions/org.inkscape.output.pdf.capypdf.usePageBleed", true);
    auto const instance = "copy" + std::string(90, 'x');
    auto const source = "curve" + std::string(90, 'y');
    // The first page follows the viewport at the origin. Keep it clear
    // of the clone on the second page, including the scaled pen.
    auto const svg = Glib::ustring::compose(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             width="100" height="100" viewBox="0 0 100 100">
          <defs>
            <view id="one" viewBox="0 0 100 100"/>
            <view id="two" viewBox="120 0 100 100"/>
            <path id="%1" inkscape:label="Edge &amp; seam" d="M0 0 Q5 12 0 24"
                  fill="none" stroke="device-cmyk(0 0 0 1)" stroke-width=".1"/>
          </defs>
          <use id="%2" inkscape:label="Front &lt;A&gt;" xlink:href="#%1" transform="translate(140 10) scale(2 1)"/>
        </svg>)svg", source, instance).raw();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const report = Preflight::inspect(*doc);
    ASSERT_EQ(report.pages.size(), 2u) << Preflight::json(report);
    auto const found = std::ranges::find_if(report.findings, [](auto const &f) {
        return f.rule == Preflight::Rule::ThinStroke;
    });
    ASSERT_NE(found, report.findings.end()) << Preflight::json(report);
    ASSERT_EQ(found->object, instance);
    ASSERT_EQ(found->source, source);
    ASSERT_EQ(found->page, 2u) << Preflight::json(report);
    ASSERT_TRUE(found->value && found->value->low < found->value->high) << Preflight::json(report);
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    show_preflight(desktop);
    settle();
    auto window = visible_preflight();
    ASSERT_TRUE(window);
    window->set_default_size(600, 360);
    settle();
    auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
    auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
    auto details = dynamic_cast<Gtk::MenuButton *>(widget("PreflightDetails"));
    auto go = dynamic_cast<Gtk::Button *>(widget("PreflightGo"));
    auto page = dynamic_cast<Gtk::DropDown *>(widget("PreflightPageFilter"));
    ASSERT_TRUE(list && details && go && page && details->get_popover());
    auto popup = details->get_popover();
    auto text = dynamic_cast<Gtk::TextView *>(UI::find_widget_by_name(*popup, "PreflightFindingText", false));
    ASSERT_TRUE(text);
    EXPECT_TRUE(details->get_mapped() && details->get_use_underline());
    EXPECT_FALSE(details->get_sensitive() || go->get_sensitive());
    EXPECT_TRUE(text->get_buffer()->get_text().empty());
    auto row = list->get_row_at_index(int(found - report.findings.begin()));
    ASSERT_TRUE(row);
    list->select_row(*row);
    ASSERT_TRUE(details->get_sensitive() && go->get_sensitive());
    details->popup();
    settle();
    expect_in_view(*text, 220, 80);
    EXPECT_FALSE(text->get_editable() || text->get_accepts_tab());
    EXPECT_TRUE(text->get_focusable() && text->get_wrap_mode() == Gtk::WrapMode::WORD_CHAR);
    // Check the plain text available for copying without selecting it or using the clipboard.
    auto const detail = text->get_buffer()->get_text().raw();
    for (auto const &part : std::vector<std::string>{
             _("Warning"), Glib::ustring::compose(_("Page %1"), 2).raw(), "#" + instance, "#" + source,
             "Front <A>", "Edge & seam", Preflight::describe(*found), Glib::ustring::format(found->value->low).raw(),
             Glib::ustring::format(found->value->high).raw()}) {
        EXPECT_NE(detail.find(part), std::string::npos) << part;
    }
    // Escape in the details leaves the selected row and the Preflight window in place.
    auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(window->gobj()));
    auto release = scope_exit([&] { g_object_unref(controllers); });
    gboolean handled = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto item = g_list_model_get_item(controllers, i);
        auto unref = scope_exit([&] { g_object_unref(item); });
        if (g_strcmp0(gtk_event_controller_get_name(GTK_EVENT_CONTROLLER(item)), "PreflightEscape")) continue;
        g_signal_emit_by_name(item, "key-pressed", GDK_KEY_Escape, 0u, GdkModifierType(0), &handled);
    }
    settle();
    ASSERT_TRUE(handled && window->get_visible() && !popup->get_visible());
    EXPECT_EQ(list->get_selected_row(), row);
    g_signal_emit_by_name(go->gobj(), "clicked");
    EXPECT_EQ(desktop.getSelection()->singleItem(), doc->getObjectById(instance));
    ASSERT_TRUE(page->grab_focus());
    page->set_selected(1);
    settle();
    EXPECT_FALSE(list->get_row_at_index(0));
    EXPECT_FALSE(details->get_sensitive() || go->get_sensitive());
    EXPECT_TRUE(text->get_buffer()->get_text().empty());
    page->set_selected(0);
    row = list->get_row_at_index(int(found - report.findings.begin()));
    ASSERT_TRUE(row);
    list->select_row(*row);
    details->popup();
    settle();
    EXPECT_EQ(text->get_buffer()->get_text().raw(), detail);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
    doc->getObjectById(instance)->setAttribute("opacity", "0");
    doc->ensureUpToDate();
    settle();
    EXPECT_FALSE(popup->get_visible() || details->get_sensitive() || go->get_sensitive());
    EXPECT_TRUE(text->get_buffer()->get_text().empty());
}

TEST(PreflightWindowTest, FilterKeepsTargetsAndResetsWithTheReport)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/extensions/org.inkscape.output.pdf.capypdf.usePageBleed", true);
    // A broken clone, a paint that can't be resolved and 56 RGB fills on two artboards. The named ink has no
    // finding and is only for the ink list.
    std::string svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1"
             width="220" height="100" viewBox="0 0 220 100">
          <defs>
            <view id="one" viewBox="0 0 100 100"/>
            <view id="two" viewBox="120 0 100 100"/>
            <linearGradient id="ink" inkscape:swatch="solid" proof:ink="A" proof:ink-alternate="#ff0000">
              <stop offset="0" stop-color="#ff0000"/>
            </linearGradient>
          </defs>
          <use id="gone" xlink:href="#nowhere"/>
          <rect id="unknown" x="80" y="80" width="8" height="8" fill="url(#nothing)"/>
          <rect id="spot" x="60" y="80" width="8" height="8" fill="url(#ink)"/>)svg";
    for (int i = 0; i < 56; ++i) {
        int const column = i % 14;
        int const x = column < 7 ? 5 + 12 * column : 125 + 12 * (column - 7);
        svg += "<rect id='fill" + std::to_string(i) + "' x='" + std::to_string(x) + "' y='" +
               std::to_string(5 + 12 * (i / 14)) + "' width='8' height='8' fill='#e31'/>";
    }
    svg += "</svg>";
    auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();

    // The report itself says what to expect. These are the categories the rest relies on.
    using enum Preflight::Severity;
    auto const report = Preflight::inspect(*doc);
    ASSERT_FALSE(report.truncated);
    auto const all = objects(report);
    auto const problems = objects(report, Problem), warnings = objects(report, Warning);
    auto const unchecked = objects(report, NotChecked);
    ASSERT_FALSE(problems.empty());
    ASSERT_GT(warnings.size(), 51u);
    ASSERT_EQ(unchecked, std::vector<std::string>{"unknown"});
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, true); };
        auto filter = dynamic_cast<Gtk::ComboBoxText *>(widget("PreflightFilter"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("PreflightCounts"));
        auto summary = dynamic_cast<Gtk::Label *>(widget("PreflightSummary"));
        auto status = dynamic_cast<Gtk::Label *>(widget("PreflightStatus"));
        auto range = dynamic_cast<Gtk::Label *>(widget("PreflightRange"));
        auto inks = dynamic_cast<Gtk::Expander *>(widget("PreflightSpotInks"));
        auto next = dynamic_cast<Gtk::Button *>(widget("PreflightNext"));
        auto go = dynamic_cast<Gtk::Button *>(widget("PreflightGo"));
        auto details = dynamic_cast<Gtk::MenuButton *>(widget("PreflightDetails"));
        ASSERT_TRUE(details && details->get_popover());
        auto detail = dynamic_cast<Gtk::TextView *>(UI::find_widget_by_name(
            *details->get_popover(), "PreflightFindingText", false));
        ASSERT_TRUE(detail);
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        ASSERT_TRUE(filter && list && counts && summary && status && range && inks && next && go && recheck);
        auto has = [](Glib::ustring const &text, std::size_t number) {
            return text.raw().find(std::to_string(number)) != std::string::npos;
        };
        auto shown = [list] { return listed(*list); };
        // Enter on a row and the button both have to find the object that the row names.
        auto locate = [&](int index, std::string const &id) {
            SCOPED_TRACE(id);
            for (bool enter : {true, false}) {
                auto row = list->get_row_at_index(index);
                ASSERT_TRUE(row);
                desktop.getSelection()->clear();
                list->select_row(*row);
                EXPECT_TRUE(go->get_sensitive());
                EXPECT_TRUE(details->get_sensitive());
                EXPECT_TRUE(detail->get_buffer()->get_text().find("#" + id) != Glib::ustring::npos);
                if (enter) g_signal_emit_by_name(list->gobj(), "row-activated", row->gobj());
                else g_signal_emit_by_name(go->gobj(), "clicked");
                ASSERT_TRUE(doc->getObjectById(id));
                EXPECT_EQ(desktop.getSelection()->singleItem(), doc->getObjectById(id));
            }
        };

        // Everything is listed at first.
        EXPECT_TRUE(filter->get_mapped() && !filter->list_mnemonic_labels().empty());
        EXPECT_EQ(filter->get_active_id(), "all");
        EXPECT_TRUE(has(filter->get_active_text(), all.size()));
        EXPECT_EQ(shown(), page_of(all, 0));
        auto const totals = counts->get_text(), scope = summary->get_text(), ink_title = inks->get_label();
        auto const hint = status->get_text();
        for (auto const &[id, wanted] : {std::pair{"problems", problems}, {"warnings", warnings},
                                         {"unchecked", unchecked}}) {
            SCOPED_TRACE(id);
            filter->set_active_id(id);
            EXPECT_EQ(shown(), page_of(wanted, 0));
            EXPECT_TRUE(has(filter->get_active_text(), wanted.size()) && has(range->get_text(), wanted.size()));
            // It also says how many there are in all.
            EXPECT_TRUE(status->get_text() != hint && has(status->get_text(), wanted.size()) &&
                        has(status->get_text(), all.size()));
            EXPECT_EQ(next->get_visible(), wanted.size() > 50);
            EXPECT_FALSE(go->get_sensitive());
            EXPECT_TRUE(inks->get_visible());
            EXPECT_EQ(inks->get_label(), ink_title);
            EXPECT_EQ(counts->get_text(), totals);
            EXPECT_EQ(summary->get_text(), scope);
        }
        locate(0, unchecked[0]);

        // The second page of a category has targets of its own, and another choice starts at its first result.
        filter->set_active_id("warnings");
        locate(0, warnings[0]);
        ASSERT_TRUE(list->get_row_at_index(0)->grab_focus());
        g_signal_emit_by_name(list->gobj(), "move-cursor", GTK_MOVEMENT_DISPLAY_LINES, 1, FALSE, FALSE);
        EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(1));
        EXPECT_TRUE(detail->get_buffer()->get_text().find("#" + warnings[1]) != Glib::ustring::npos);
        g_signal_emit_by_name(next->gobj(), "clicked");
        EXPECT_FALSE(details->get_sensitive());
        EXPECT_TRUE(detail->get_buffer()->get_text().empty());
        EXPECT_EQ(shown(), page_of(warnings, 50));
        locate(0, warnings[50]);
        locate(static_cast<int>(warnings.size()) - 51, warnings.back());
        filter->set_active_id("unchecked");
        locate(0, unchecked[0]);
        filter->set_active_id("warnings");
        EXPECT_EQ(shown(), page_of(warnings, 0));
        filter->set_active_id("all");
        EXPECT_EQ(status->get_text(), hint);
        g_signal_emit_by_name(next->gobj(), "clicked");
        EXPECT_EQ(shown(), page_of(all, 50));
        locate(static_cast<int>(all.size()) - 51, all.back());

        // Document pages and batches of 50 results are independent. Switching
        // pages resets the batch, keeps the category and updates its count.
        auto page = dynamic_cast<Gtk::DropDown *>(widget("PreflightPageFilter"));
        ASSERT_TRUE(page && page->get_mapped() && !page->list_mnemonic_labels().empty());
        EXPECT_EQ(page->get_selected(), 0u);
        ASSERT_EQ(page->get_model()->get_n_items(), 4u);
        filter->set_active_id("warnings");
        g_signal_emit_by_name(next->gobj(), "clicked");
        EXPECT_EQ(shown(), page_of(warnings, 50));
        for (unsigned p : {2, 1}) {
            std::vector<std::string> expected;
            for (auto const &f : report.findings) {
                if (f.page == p && f.severity == Warning) expected.push_back(f.object);
            }
            ASSERT_FALSE(expected.empty());
            page->set_selected(p);
            EXPECT_EQ(filter->get_active_id(), "warnings");
            EXPECT_EQ(shown(), page_of(expected, 0));
            EXPECT_TRUE(has(filter->get_active_text(), expected.size()));
            EXPECT_TRUE(has(range->get_text(), expected.size()));
            EXPECT_TRUE(has(status->get_text(), all.size()));
            EXPECT_EQ(next->get_visible(), expected.size() > 50);
            EXPECT_FALSE(go->get_sensitive());
            EXPECT_EQ(counts->get_text(), totals);
            EXPECT_EQ(summary->get_text(), scope);
            EXPECT_EQ(inks->get_label(), ink_title);
            locate(0, expected.front());
            if (expected.size() > 50) {
                g_signal_emit_by_name(next->gobj(), "clicked");
                EXPECT_EQ(shown(), page_of(expected, 50));
                locate(0, expected[50]);
            }
        }
        filter->set_active_id("unchecked");
        EXPECT_EQ(shown(), unchecked);
        page->set_selected(2);
        EXPECT_TRUE(shown().empty() && has(filter->get_active_text(), 0));
        EXPECT_FALSE(details->get_sensitive());
        EXPECT_TRUE(detail->get_buffer()->get_text().empty());
        EXPECT_TRUE(has(status->get_text(), all.size()));
        EXPECT_NE(status->get_text(), _("No findings from these checks."));
        filter->set_active_id("problems");
        page->set_selected(3); // No page number, including the unresolved clone.
        EXPECT_EQ(shown(), std::vector<std::string>{"gone"});
        locate(0, "gone");
        EXPECT_TRUE(detail->get_buffer()->get_text().find(_("No page")) != Glib::ustring::npos);
        page->set_selected(0);
        EXPECT_EQ(shown(), problems);
        filter->set_active_id("all");
        EXPECT_EQ(status->get_text(), hint);

        // In a small window the filter and the first result are in view together, also from short to long.
        window->set_default_size(600, 360);
        settle();
        // Leave the list's keyboard cursor before rebuilding it, just as when operating the filter.
        ASSERT_TRUE(filter->grab_focus());
        for (auto id : {"unchecked", "warnings", "problems", "all"}) {
            SCOPED_TRACE(id);
            filter->set_active_id(id);
            settle();
            expect_in_view(*filter, 90, 22);
            expect_in_view(*page, 80, 22);
            auto row = list->get_row_at_index(0);
            ASSERT_TRUE(row);
            expect_in_view(*row, 250, 40);
            EXPECT_TRUE(details->get_mapped());
            EXPECT_FALSE(list->get_selected_row());
            EXPECT_FALSE(details->get_sensitive());
            EXPECT_FALSE(go->get_sensitive());
            EXPECT_TRUE(detail->get_buffer()->get_text().empty());
            int minimum;
            gtk_widget_measure(details->get_parent()->gobj(), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, nullptr,
                               nullptr, nullptr);
            EXPECT_LE(minimum, 600 - 2 * 18); // Footer, leaving the window's margins.
        }
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));

        // An edit clears the results and the filter. The next check starts with everything.
        filter->set_active_id("unchecked");
        page->set_selected(1);
        ASSERT_TRUE(page->grab_focus());
        doc->getObjectById("unknown")->setAttribute("fill", "#087");
        doc->ensureUpToDate();
        settle();
        EXPECT_TRUE(shown().empty());
        EXPECT_FALSE(filter->get_mapped() || page->get_mapped() || go->get_sensitive());
        EXPECT_TRUE(range->get_text().empty() && counts->get_text().empty());
        EXPECT_EQ(window->get_focus(), recheck);
        auto const later = Preflight::inspect(*doc);
        ASSERT_TRUE(objects(later, NotChecked).empty());
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        EXPECT_TRUE(filter->get_mapped());
        EXPECT_EQ(page->get_selected(), 0u);
        EXPECT_EQ(filter->get_active_id(), "all");
        EXPECT_EQ(shown(), page_of(objects(later), 0));

        // A category without findings doesn't read like a clean report.
        filter->set_active_id("unchecked");
        EXPECT_TRUE(shown().empty());
        EXPECT_TRUE(filter->is_visible() && has(filter->get_active_text(), 0) && has(range->get_text(), 0));
        EXPECT_TRUE(has(status->get_text(), later.findings.size()));
        EXPECT_NE(status->get_text(), _("No findings from these checks."));
        EXPECT_FALSE(next->get_visible() || go->get_sensitive());
        // Checking again without an edit also goes back to everything.
        g_signal_emit_by_name(recheck->gobj(), "clicked");
        settle();
        EXPECT_EQ(filter->get_active_id(), "all");
        EXPECT_EQ(shown(), page_of(objects(later), 0));
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, FindKeepsTheSelectionAndResetsWithTheReport)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/extensions/org.inkscape.output.pdf.capypdf.usePageBleed", true);
    // A broken clone, an unknown paint, a clone of a named thin line, live text and 70 RGB fills on two artboards.
    // The label of fill3 has capitals and a separate diaeresis.
    std::string svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             width="100" height="100" viewBox="0 0 100 100">
          <defs>
            <view id="one" viewBox="0 0 100 100"/>
            <view id="two" viewBox="120 0 100 100"/>
            <path id="curve" inkscape:label="Quelle" d="M0 0 Q5 12 0 24" fill="none"
                  stroke="device-cmyk(0 0 0 1)" stroke-width=".1"/>
          </defs>
          <use id="gone" xlink:href="#nowhere"/>
          <rect id="unknown" x="80" y="80" width="8" height="8" fill="url(#nothing)"/>
          <use id="copy" inkscape:label="Front" xlink:href="#curve" transform="translate(140 70) scale(2 1)"/>
          <text id="note" x="10" y="90" font-size="8" font-family="sans-serif" fill="#e31">Zebra</text>)svg";
    for (int i = 0; i < 70; ++i) {
        int const column = i % 14;
        int const x = column < 7 ? 5 + 12 * column : 125 + 12 * (column - 7);
        svg += "<rect id='fill" + std::to_string(i) + "' x='" + std::to_string(x) + "' y='" +
               std::to_string(5 + 12 * (i / 14)) + "' width='8' height='8' fill='#e31'" +
               (i == 3 ? " inkscape:label='GRU\u0308SSE [A.C]'/>" : "/>");
    }
    svg += "</svg>";
    auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();

    // The report itself says what is there to be found.
    auto const report = Preflight::inspect(*doc);
    ASSERT_FALSE(report.truncated);
    auto const all = objects(report);
    auto where = [&](auto const &test) {
        std::vector<std::string> ids;
        for (auto const &f : report.findings) if (test(f)) ids.push_back(f.object);
        return ids;
    };
    auto const fives = where([](auto const &f) { return f.object.starts_with("fill5"); });
    auto const clones = where([](auto const &f) { return f.source == "curve"; });
    auto const unknown = std::ranges::find(report.findings, std::string("unknown"), &Preflight::Finding::object);
    ASSERT_NE(unknown, report.findings.end());
    auto const reason = Preflight::describe(*unknown);
    auto const alike = where([&](auto const &f) { return Preflight::describe(f) == reason; });
    ASSERT_EQ(fives.size(), 11u);
    ASSERT_FALSE(clones.empty());
    for (std::string const id : {"fill3", "fill7", "fill55"}) ASSERT_EQ(std::ranges::count(all, id), 1) << id;
    auto place = [&](std::string const &id) -> std::size_t { return std::ranges::find(all, id) - all.begin(); };
    ASSERT_LT(place("note"), all.size());
    auto const early = place("fill7"), late = place("fill55");
    ASSERT_LT(early, 50u);
    ASSERT_TRUE(late >= 50 && late < 100) << late;
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        auto expect_unchanged = [&](char const *step) {
            // Compare the serialized bytes. Locale collation can disagree for
            // long strings with combining marks in the Windows test profile.
            auto const now = sp_repr_save_buf(doc->getReprDoc());
            EXPECT_EQ(xml.raw(), now.raw()) << step;
        };
        show_preflight(desktop);
        settle();
        expect_unchanged("after opening");
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
        auto find = dynamic_cast<Gtk::Entry *>(widget("PreflightFind"));
        auto clear = dynamic_cast<Gtk::Button *>(widget("PreflightFindClear"));
        auto open = dynamic_cast<Gtk::Button *>(widget("PreflightFindOpen"));
        auto close_find = dynamic_cast<Gtk::Button *>(widget("PreflightFindClose"));
        ASSERT_TRUE(open && close_find);
        auto filter = dynamic_cast<Gtk::ComboBoxText *>(widget("PreflightFilter"));
        auto page = dynamic_cast<Gtk::DropDown *>(widget("PreflightPageFilter"));
        auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
        auto counts = dynamic_cast<Gtk::Label *>(widget("PreflightCounts"));
        auto status = dynamic_cast<Gtk::Label *>(widget("PreflightStatus"));
        auto range = dynamic_cast<Gtk::Label *>(widget("PreflightRange"));
        auto next = dynamic_cast<Gtk::Button *>(widget("PreflightNext"));
        auto go = dynamic_cast<Gtk::Button *>(widget("PreflightGo"));
        auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
        auto details = dynamic_cast<Gtk::MenuButton *>(widget("PreflightDetails"));
        ASSERT_TRUE(find && clear && filter && page && list && counts && status && range && next && go && recheck);
        ASSERT_TRUE(details && details->get_popover());
        auto detail = dynamic_cast<Gtk::TextView *>(UI::find_widget_by_name(
            *details->get_popover(), "PreflightFindingText", false));
        ASSERT_TRUE(detail);
        auto has = [](Glib::ustring const &text, std::size_t number) {
            return text.raw().find(std::to_string(number)) != std::string::npos;
        };
        auto click = [](Gtk::Button *button) { g_signal_emit_by_name(button->gobj(), "clicked"); };
        auto ctrl_f = [&]() -> bool {
            auto keys = window_controller(*window, "PreflightFindShortcut");
            if (!keys) return false;
            auto shortcut = GTK_SHORTCUT(g_list_model_get_item(G_LIST_MODEL(keys), 0));
            auto unref = scope_exit([&] { g_object_unref(shortcut); });
            auto trigger = GTK_KEYVAL_TRIGGER(gtk_shortcut_get_trigger(shortcut));
            EXPECT_EQ(gtk_keyval_trigger_get_keyval(trigger), guint(GDK_KEY_f));
            EXPECT_EQ(gtk_keyval_trigger_get_modifiers(trigger), GDK_CONTROL_MASK);
            bool const handled = gtk_shortcut_action_activate(gtk_shortcut_get_action(shortcut),
                GtkShortcutActionFlags(0), GTK_WIDGET(window->gobj()), nullptr);
            settle();
            return handled;
        };
        auto escape = [&] {
            gboolean handled = FALSE;
            g_signal_emit_by_name(window_controller(*window, "PreflightEscape"), "key-pressed", GDK_KEY_Escape, 0u,
                                  GdkModifierType(0), &handled);
            settle();
            EXPECT_TRUE(handled);
        };
        // The selected row, the details and the button all have to mean the same finding.
        auto expect_selected = [&](std::string const &id) {
            SCOPED_TRACE(id);
            auto row = list->get_selected_row();
            ASSERT_TRUE(row);
            EXPECT_EQ(listed(*list).at(row->get_index()), id);
            EXPECT_TRUE(details->get_sensitive());
            EXPECT_TRUE(detail->get_buffer()->get_text().find("#" + id) != Glib::ustring::npos);
            desktop.getSelection()->clear();
            click(go);
            EXPECT_EQ(desktop.getSelection()->singleItem(), doc->getObjectById(id));
        };
        auto expect_none_selected = [&] {
            EXPECT_FALSE(list->get_selected_row() || go->get_sensitive() || details->get_sensitive());
            EXPECT_TRUE(detail->get_buffer()->get_text().empty());
        };

        // Nothing is on show until it is asked for, also in a small window.
        window->set_default_size(600, 360);
        settle();
        EXPECT_FALSE(find->get_mapped() || clear->get_mapped());
        EXPECT_FALSE(find->list_mnemonic_labels().empty() || find->get_tooltip_text().empty());
        auto const hint = status->get_text(), totals = counts->get_text();
        auto const choice = filter->get_active_text();
        EXPECT_EQ(listed(*list), page_of(all, 0));

        ASSERT_TRUE(open->get_mapped());
        click(open);
        settle();
        ASSERT_TRUE(find->get_mapped() && close_find->get_mapped());
        find->set_text("fill7");
        EXPECT_EQ(listed(*list), std::vector<std::string>{"fill7"});
        click(close_find);
        settle();
        EXPECT_TRUE(find->get_text().empty() && !find->get_mapped());
        EXPECT_EQ(listed(*list), page_of(all, 0));

        expect_unchanged("after filtering");
        // Pick a finding on the second page of the list. It stays selected while it matches.
        click(next);
        list->select_row(*list->get_row_at_index(int(late - 50)));
        ASSERT_TRUE(ctrl_f());
        EXPECT_TRUE(find->get_mapped() && UI::contains_focus(*find));
        EXPECT_FALSE(clear->get_sensitive());
        ASSERT_NO_FATAL_FAILURE(expect_selected("fill55"));
        find->set_text("FILL5");
        settle();
        EXPECT_EQ(listed(*list), fives);
        ASSERT_NO_FATAL_FAILURE(expect_selected("fill55"));
        expect_in_view(*list->get_selected_row(), 250, 40);
        EXPECT_TRUE(UI::contains_focus(*find) && clear->get_sensitive());
        EXPECT_TRUE(has(range->get_text(), fives.size()) && has(status->get_text(), fives.size()) &&
                    has(status->get_text(), all.size()));
        EXPECT_FALSE(next->get_visible());
        // Without the text it is back among its neighbours, and still in view.
        click(clear);
        settle();
        EXPECT_TRUE(find->get_text().empty() && UI::contains_focus(*find) && !clear->get_sensitive());
        EXPECT_EQ(listed(*list), page_of(all, 50));
        ASSERT_NO_FATAL_FAILURE(expect_selected("fill55"));
        expect_in_view(*list->get_selected_row(), 250, 40);
        EXPECT_EQ(status->get_text(), hint);

        // Text that leaves it out also takes the selection away. Enter goes to the first match.
        find->set_text("fill7");
        settle();
        EXPECT_EQ(listed(*list), std::vector<std::string>{"fill7"});
        expect_none_selected();
        expect_in_view(*filter, 90, 22);
        expect_in_view(*list->get_row_at_index(0), 250, 40);
        g_signal_emit_by_name(find->gobj(), "activate");
        EXPECT_TRUE(UI::contains_focus(*list));
        ASSERT_NO_FATAL_FAILURE(expect_selected("fill7"));

        // The other filters still apply, and their counts remain those of the report.
        ASSERT_TRUE(page->grab_focus());
        page->set_selected(1);
        EXPECT_TRUE(listed(*list).empty() && has(range->get_text(), 0) && has(status->get_text(), all.size()));
        EXPECT_NE(status->get_text(), _("No findings from these checks."));
        expect_none_selected();
        page->set_selected(2);
        EXPECT_EQ(listed(*list), std::vector<std::string>{"fill7"});
        filter->set_active_id("problems");
        EXPECT_TRUE(listed(*list).empty());
        page->set_selected(0);
        filter->set_active_id("all");
        EXPECT_EQ(listed(*list), std::vector<std::string>{"fill7"});
        EXPECT_EQ(filter->get_active_text(), choice);
        EXPECT_EQ(counts->get_text(), totals);

        // Case and accents fold, the rest is literal. The words in the drawing aren't searched.
        for (auto const &[text, wanted] : std::vector<std::pair<std::string, std::vector<std::string>>>{
                 {"grüße", {"fill3"}}, {"[a.c]", {"fill3"}}, {"#FILL3", where([](auto const &f) {
                     return f.object.starts_with("fill3"); })},
                 {"quelle", clones}, {"#curve", clones}, {Glib::ustring(reason).uppercase().raw(), alike},
                 {"fill[37]", {}}, {"f.*7", {}}, {"zebra", {}}}) {
            SCOPED_TRACE(text);
            find->set_text(text);
            EXPECT_EQ(listed(*list), wanted);
            expect_none_selected();
        }

        // Escape clears the text, closes the field and only then the window.
        ASSERT_TRUE(ctrl_f());
        find->set_text("fill7");
        list->select_row(*list->get_row_at_index(0));
        escape();
        EXPECT_TRUE(find->get_text().empty() && find->get_mapped() && UI::contains_focus(*find));
        EXPECT_EQ(listed(*list), page_of(all, 0));
        ASSERT_NO_FATAL_FAILURE(expect_selected("fill7"));
        escape();
        EXPECT_FALSE(find->get_mapped());
        EXPECT_TRUE(window->get_visible());
        EXPECT_EQ(window->get_focus(), list->get_selected_row());

        expect_unchanged("after go to");
        // Another check starts without the text, and so does the one after an edit.
        ASSERT_TRUE(ctrl_f());
        find->set_text("fill7");
        click(recheck);
        settle();
        EXPECT_TRUE(find->get_text().empty() && !find->get_mapped());
        EXPECT_EQ(listed(*list), page_of(all, 0));
        EXPECT_EQ(status->get_text(), hint);
        expect_none_selected();
        expect_unchanged("after recheck");
        ASSERT_TRUE(ctrl_f());
        find->set_text("fill7");
        list->select_row(*list->get_row_at_index(0));
        doc->getObjectById("fill7")->setAttribute("inkscape:label", "Renamed");
        doc->getObjectById("fill7")->setAttribute("x", "126");
        doc->ensureUpToDate();
        settle();
        EXPECT_TRUE(listed(*list).empty() && range->get_text().empty() && counts->get_text().empty());
        EXPECT_TRUE(find->get_text().empty() && !find->get_mapped());
        expect_none_selected();
        EXPECT_EQ(window->get_focus(), recheck);
        EXPECT_FALSE(ctrl_f());
        EXPECT_FALSE(find->get_mapped());
        click(recheck);
        settle();
        EXPECT_EQ(listed(*list), page_of(objects(Preflight::inspect(*doc)), 0));
        // Names are read again for the new report.
        ASSERT_TRUE(ctrl_f());
        find->set_text("renamed");
        EXPECT_EQ(listed(*list), std::vector<std::string>{"fill7"});
        // Enter moves from Find to the actual row. An edit now removes the
        // focused row as well as the search and its old navigation target.
        g_signal_emit_by_name(find->gobj(), "activate");
        ASSERT_TRUE(UI::contains_focus(*list));
        ASSERT_NO_FATAL_FAILURE(expect_selected("fill7"));
        doc->getObjectById("fill7")->setAttribute("fill", "#1af");
        doc->ensureUpToDate();
        settle();
        EXPECT_EQ(window->get_focus(), recheck);
        EXPECT_TRUE(listed(*list).empty() && !find->get_mapped());
        expect_none_selected();
        click(recheck);
        settle();
        ASSERT_TRUE(ctrl_f());
        find->set_text("renamed");
        EXPECT_EQ(listed(*list), std::vector<std::string>{"fill7"});
        escape();
        escape();
        EXPECT_TRUE(window->get_visible());
        escape();
        // Closing hides the window, so don't use it after this.
        EXPECT_FALSE(visible_preflight());
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, ReportTextIncludesAllMatchesAndClearsOnEdit)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/extensions/org.inkscape.output.pdf.capypdf.usePageBleed", true);
    std::string svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg"
        xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
        width="700" height="100" viewBox="0 0 700 100">)svg";
    for (int i = 0; i < 60; ++i) {
        svg += "<rect id='chip" + std::to_string(i) + "' x='" + std::to_string(8 + 11 * i) +
               "' y='30' width='9' height='18' fill='#e31'" +
               (i == 59 ? " inkscape:label='A &amp; B'/>" : "/>");
    }
    svg += "</svg>";
    auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const report = Preflight::inspect(*doc);
    ASSERT_EQ(report.findings.size(), 60u) << Preflight::json(report);
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    show_preflight(desktop);
    settle();
    auto window = visible_preflight();
    ASSERT_TRUE(window);
    auto close = scope_exit([&] { window->close(); settle(); });
    window->set_default_size(600, 360);
    settle();
    auto widget = [window](char const *name) { return UI::find_widget_by_name(*window, name, false); };
    auto read = dynamic_cast<Gtk::MenuButton *>(widget("PreflightReadReport"));
    auto recheck = dynamic_cast<Gtk::Button *>(widget("PreflightRecheck"));
    auto find = dynamic_cast<Gtk::Entry *>(widget("PreflightFind"));
    auto open = dynamic_cast<Gtk::Button *>(widget("PreflightFindOpen"));
    auto list = dynamic_cast<Gtk::ListBox *>(widget("PreflightFindings"));
    ASSERT_TRUE(recheck && read && read->get_popover() && find && open && list);
    auto text = dynamic_cast<Gtk::TextView *>(UI::find_widget_by_name(
        *read->get_popover(), "PreflightReportText", false));
    ASSERT_TRUE(text);
    auto buffer = text->get_buffer();
    EXPECT_TRUE(buffer->get_text().empty());
    ASSERT_EQ(listed(*list).size(), 50u);
    read->popup();
    settle();
    EXPECT_TRUE(text->get_mapped() && UI::contains_focus(*text));
    EXPECT_FALSE(text->get_editable() || text->get_accepts_tab());
    auto const whole = buffer->get_text().raw();
    EXPECT_NE(whole.find("100%"), std::string::npos);
    EXPECT_NE(whole.find("150 ppi"), std::string::npos);
    EXPECT_NE(whole.find("#chip0"), std::string::npos);
    EXPECT_NE(whole.find("#chip59"), std::string::npos);
    EXPECT_NE(whole.find("\"A & B\""), std::string::npos);
    read->popdown();
    settle();
    EXPECT_TRUE(buffer->get_text().empty());
    g_signal_emit_by_name(open->gobj(), "clicked");
    settle();
    find->set_text("not found");
    read->popup();
    settle();
    EXPECT_NE(buffer->get_text().raw().find("0 of 60"), std::string::npos);
    EXPECT_EQ(buffer->get_text().raw().find("#chip"), std::string::npos);
    read->popdown();
    settle();
    find->set_text("CHIP59");
    read->popup();
    settle();
    auto const part = buffer->get_text().raw();
    EXPECT_NE(part.find("1 of 60"), std::string::npos);
    EXPECT_NE(part.find("\"CHIP59\""), std::string::npos);
    EXPECT_NE(part.find("#chip59"), std::string::npos);
    EXPECT_EQ(part.find("#chip0"), std::string::npos);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), xml.raw());
    buffer->select_range(buffer->begin(), buffer->end());
    doc->getObjectById("chip59")->setAttribute("fill", "#134");
    doc->ensureUpToDate();
    settle();
    EXPECT_TRUE(buffer->get_text().empty());
    EXPECT_FALSE(read->get_sensitive() || text->get_mapped());
    EXPECT_EQ(window->get_focus(), recheck);
}

TEST(PreflightWindowTest, GoToFramesTinyMarksAndDeviceHairlines)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" width="300" height="100">
          <g transform="translate(100 30)">
            <g fill="none" stroke="black">
              <path id="across" d="M10 12 H70" style="-inkscape-stroke:hairline;stroke-width:0"/>
              <path id="down" d="M24 18 V38" style="-inkscape-stroke:hairline;stroke-width:0"/>
              <path id="thin" d="M10 42 H70" stroke-width=".02"/>
            </g>
            <rect id="tiny" x="79.975" y="27.975" width=".05" height=".05" fill="#e31"/>
            <rect id="normal" x="3" y="9" width="70" height="16"/>
            <text id="frame" proof:text-frame="M10 12 H70 V27 H10 Z" proof:text-overflow="hidden"/>
            <path id="empty"/>
          </g>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const report = Preflight::inspect(*doc);
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    show_preflight(desktop);
    settle();
    auto window = visible_preflight();
    ASSERT_TRUE(window);
    auto list = dynamic_cast<Gtk::ListBox *>(UI::find_widget_by_name(*window, "PreflightFindings", true));
    ASSERT_TRUE(list);
    auto item = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id)); };
    for (auto id : {"across", "down", "thin"}) {
        SCOPED_TRACE(id);
        auto const found = std::ranges::find(report.findings, id, &Preflight::Finding::object);
        ASSERT_NE(found, report.findings.end());
        auto row = list->get_row_at_index(int(found - report.findings.begin()));
        ASSERT_TRUE(row);
        g_signal_emit_by_name(list->gobj(), "row-activated", row->gobj());
        EXPECT_EQ(desktop.getSelection()->singleItem(), item(id));
    }
    // The isolated desktop has no host widget. Check the exact rectangles
    // sent to the real desktop's zoom and cue paths without moving a view.
    auto check = [&](char const *id, Geom::Rect expected, bool cue) {
        SCOPED_TRACE(id);
        ASSERT_TRUE(item(id));
        auto const focus = details::preflight_focus(*item(id));
        ASSERT_TRUE(focus.view);
        expected *= doc->doc2dt();
        EXPECT_NEAR(focus.view->left(), expected.left(), 1e-6);
        EXPECT_NEAR(focus.view->right(), expected.right(), 1e-6);
        EXPECT_NEAR(focus.view->top(), expected.top(), 1e-6);
        EXPECT_NEAR(focus.view->bottom(), expected.bottom(), 1e-6);
        ASSERT_EQ(bool(focus.cue), cue);
        if (cue) EXPECT_EQ(focus.cue, item(id)->desktopVisualBounds());
    };
    check("across", {110, 41, 170, 43}, true);
    check("down", {123, 48, 125, 68}, true);
    check("thin", {110, 71, 170, 73}, true);
    check("tiny", {179, 57, 181, 59}, true);
    check("normal", {103, 39, 173, 55}, false);
    check("frame", {110, 42, 170, 57}, false);
    ASSERT_TRUE(item("empty"));
    EXPECT_FALSE(details::preflight_focus(*item("empty")).view);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
}

/// The limits and the saved sets of an open Preflight window.
struct LimitControls
{
    Gtk::SpinButton *scale, *ppi, *type, *line, *margin, *cmyk;
    Gtk::CheckButton *bleed;
    Gtk::Button *recheck, *apply, *remove, *confirm, *cancel, *save;
    Gtk::ListBox *findings;
    Gtk::Label *counts, *status, *note, *values;
    Gtk::MenuButton *saved;
    Gtk::DropDown *choice;
    Gtk::Entry *name;
    Gtk::Box *question;

    void find(Gtk::Window &window)
    {
        auto get = [](Gtk::Widget &parent, char const *id, auto *&result) {
            result = dynamic_cast<std::remove_reference_t<decltype(result)>>(
                UI::find_widget_by_name(parent, id, false));
            ASSERT_TRUE(result) << id;
        };
        get(window, "PreflightScale", scale);
        get(window, "PreflightPpi", ppi);
        get(window, "PreflightType", type);
        get(window, "PreflightLine", line);
        get(window, "PreflightTextMargin", margin);
        get(window, "PreflightCmykLimit", cmyk);
        get(window, "PreflightBleed", bleed);
        get(window, "PreflightRecheck", recheck);
        get(window, "PreflightFindings", findings);
        get(window, "PreflightCounts", counts);
        get(window, "PreflightStatus", status);
        get(window, "PreflightSavedLimits", saved);
        ASSERT_TRUE(saved && saved->get_popover());
        auto &popover = *saved->get_popover();
        get(popover, "PreflightLimitSet", choice);
        get(popover, "PreflightLimitValues", values);
        get(popover, "PreflightLimitApply", apply);
        get(popover, "PreflightLimitDelete", remove);
        get(popover, "PreflightLimitQuestion", question);
        get(popover, "PreflightLimitDeleteConfirm", confirm);
        get(popover, "PreflightLimitDeleteCancel", cancel);
        get(popover, "PreflightLimitName", name);
        get(popover, "PreflightLimitSave", save);
        get(popover, "PreflightLimitNote", note);
    }

    static void click(Gtk::Button *button) { g_signal_emit_by_name(button->gobj(), "clicked"); }

    void check() const
    {
        click(recheck);
        settle();
    }

    void open() const
    {
        saved->popup();
        settle();
        EXPECT_TRUE(saved->get_popover()->get_visible());
    }

    /// Everything that decides what is checked, as it is shown.
    std::vector<std::string> rules() const
    {
        std::vector<std::string> result{bleed->get_active() ? "bleed" : "trim"};
        for (auto field : {scale, ppi, type, line, margin, cmyk}) result.push_back(field->get_text().raw());
        return result;
    }

    void expect_limits(double p, double t, double l, double m, double c) const
    {
        EXPECT_DOUBLE_EQ(ppi->get_value(), p);
        EXPECT_DOUBLE_EQ(type->get_value(), t);
        EXPECT_DOUBLE_EQ(line->get_value(), l);
        EXPECT_DOUBLE_EQ(margin->get_value(), m);
        EXPECT_DOUBLE_EQ(cmyk->get_value(), c);
        for (auto field : {ppi, type, line, margin, cmyk}) {
            EXPECT_FALSE(field->get_text().empty() || field->has_css_class("error")) << field->get_name();
        }
    }
};

/// Take away any sets of the profile. Call it only with temporary preferences.
void clear_limit_sets()
{
    auto prefs = Preferences::get();
    for (unsigned i = 0; i < PreflightLimits::MAX_SETS; ++i) {
        auto const path = PreflightLimits::Detail::path(i);
        if (prefs->hasPref(path)) prefs->remove(path);
    }
}

/// A 0.075 pt process stroke. It is too thin for the initial limit at 100% and at 200%.
auto thin_line()
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='100'>"
        "<path id='line' d='M10 50H110' fill='none' stroke='device-cmyk(0 0 0 1)' stroke-width='.1'/>"
        "</svg>"));
    if (doc) doc->ensureUpToDate();
    return doc;
}

TEST(PreflightWindowTest, LimitCalculationsRoundOnceForRecheckAndSave)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto restore = Preferences::get()->temporaryPreferences();
    clear_limit_sets();
    auto doc = thin_line();
    ASSERT_TRUE(doc);
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        LimitControls c;
        ASSERT_NO_FATAL_FAILURE(c.find(*window));
        for (auto field : {c.scale, c.ppi, c.type, c.line, c.margin, c.cmyk}) {
            EXPECT_FALSE(field->get_numeric() || field->get_tooltip_text().empty()) << field->get_name();
            EXPECT_GE(field->get_width_chars(), 9);
        }
        c.scale->set_text("50% * 2");
        c.ppi->set_text("600 ppi / 2");
        c.type->set_text("20mm + 3pt");
        c.line->set_text("0.15 pt / 2");
        c.margin->set_text("1/8 in");
        c.margin->update(); // The same conversion when focus leaves before Recheck.
        EXPECT_DOUBLE_EQ(c.margin->get_value(), 3.18);
        c.cmyk->set_text("300% - 20");
        EXPECT_TRUE(c.counts->get_text().empty());
        c.check();
        EXPECT_DOUBLE_EQ(c.scale->get_value(), 100);
        c.expect_limits(300, 59.69, .08, 3.18, 280);
        // The 0.075 pt line is below the displayed 0.08 pt limit.
        ASSERT_FALSE(c.counts->get_text().empty());
        EXPECT_TRUE(c.findings->get_row_at_index(0));
        auto const displayed = c.rules();
        for (auto const &entry : displayed) EXPECT_EQ(entry.find_first_of("*/%+"), std::string::npos) << entry;
        c.check();
        EXPECT_EQ(c.rules(), displayed);
        EXPECT_TRUE(c.findings->get_row_at_index(0));
        c.line->set_text("7 / 100");
        c.check();
        EXPECT_DOUBLE_EQ(c.line->get_value(), .07);
        EXPECT_FALSE(c.findings->get_row_at_index(0));

        c.open();
        c.name->set_text("Calculated");
        // The exact upper bound can convert a few ulps above 100000 pt.
        c.type->set_text("2 in * 100000 / 144");
        c.line->set_text("1 pt / 3");
        c.margin->set_text("2 mm - 2");
        c.cmyk->set_text("200% * 2");
        c.click(c.save);
        auto const sets = PreflightLimits::list();
        ASSERT_EQ(sets.size(), 1u);
        EXPECT_DOUBLE_EQ(sets[0].limits.minimum_em_pt, 100000);
        EXPECT_DOUBLE_EQ(sets[0].limits.minimum_line_pt, .33);
        EXPECT_DOUBLE_EQ(sets[0].limits.text_margin_mm, 0);
        EXPECT_DOUBLE_EQ(sets[0].limits.maximum_cmyk_percent, 400);
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, LimitCalculationsLeaveInvalidEditsSelected)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto doc = thin_line();
    ASSERT_TRUE(doc);
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        LimitControls c;
        ASSERT_NO_FATAL_FAILURE(c.find(*window));
        for (auto const &[field, bad] : {
                 std::pair{c.scale, "100% +"}, {c.scale, "100000 + .001"}, {c.ppi, "3 in"},
                 {c.ppi, "601 ppi / 2"}, {c.type, "12 pt / 0"}, {c.line, "0.075 pt"},
                 {c.margin, "1 mm / 1000"}, {c.margin, "1 mm - 2"}, {c.cmyk, "401% - .5"},
                 {c.cmyk, "399% / 2"}}) {
            SCOPED_TRACE(bad);
            auto const good = field->get_text();
            auto const value = field->get_value();
            ASSERT_TRUE(field->grab_focus());
            field->set_text(bad);
            field->update();
            c.check();
            EXPECT_TRUE(c.counts->get_text().empty() && !c.findings->get_row_at_index(0));
            EXPECT_TRUE(field->has_css_class("error") && UI::contains_focus(*field));
            EXPECT_EQ(field->get_text(), bad);
            EXPECT_DOUBLE_EQ(field->get_value(), value);
            int start = 0, end = 0;
            EXPECT_TRUE(field->get_selection_bounds(start, end));
            EXPECT_EQ(start, 0);
            EXPECT_EQ(end, static_cast<int>(field->get_text().size()));
            field->set_text(good);
            EXPECT_FALSE(field->has_css_class("error"));
        }
        c.ppi->set_text("1200 / 4");
        c.check();
        EXPECT_DOUBLE_EQ(c.ppi->get_value(), 300);
        EXPECT_FALSE(c.counts->get_text().empty());
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, SavedLimitsApplyOnlyWhenAskedAndKeepTheJob)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    clear_limit_sets();
    Glib::ustring const pdf_bleed = "/extensions/org.inkscape.output.pdf.capypdf.usePageBleed";
    prefs->setBool(pdf_bleed, true);
    auto doc = thin_line();
    ASSERT_TRUE(doc);
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        LimitControls c;
        ASSERT_NO_FATAL_FAILURE(c.find(*window));
        c.open();
        EXPECT_FALSE(c.apply->get_sensitive() || c.remove->get_sensitive() || c.question->get_visible());
        EXPECT_FALSE(c.choice->list_mnemonic_labels().empty() || c.name->list_mnemonic_labels().empty());
        EXPECT_TRUE(PreflightLimits::list().empty());

        // Save the text as typed, with a job scale that can't be checked and other bleed than at first.
        c.bleed->set_active(false);
        c.scale->set_text("100001");
        c.check();
        EXPECT_TRUE(c.scale->has_css_class("error"));
        c.ppi->set_text("457");
        c.type->set_text("7.5");
        c.line->set_text("0.07");
        c.margin->set_text("0");
        c.cmyk->set_text("0");
        c.open();
        std::string const name(PreflightLimits::MAX_NAME, 'W');
        c.name->set_text("  " + name + " ");
        c.click(c.save);
        auto const sets = PreflightLimits::list();
        ASSERT_EQ(sets.size(), 1u);
        EXPECT_EQ(sets[0].name.raw(), name);
        EXPECT_DOUBLE_EQ(sets[0].limits.minimum_ppi, 457);
        EXPECT_DOUBLE_EQ(sets[0].limits.minimum_em_pt, 7.5);
        EXPECT_DOUBLE_EQ(sets[0].limits.minimum_line_pt, .07);
        EXPECT_DOUBLE_EQ(sets[0].limits.text_margin_mm, 0);
        EXPECT_DOUBLE_EQ(sets[0].limits.maximum_cmyk_percent, 0);
        EXPECT_TRUE(c.name->get_text().empty() && !c.note->get_text().empty());
        EXPECT_EQ(c.scale->get_text(), "100001");
        EXPECT_TRUE(c.scale->has_css_class("error"));
        EXPECT_FALSE(c.bleed->get_active());
        // A long name neither widens the popover nor the window.
        settle();
        int natural;
        gtk_widget_measure(GTK_WIDGET(c.saved->get_popover()->gobj()), GTK_ORIENTATION_HORIZONTAL, -1, nullptr,
                           &natural, nullptr, nullptr);
        EXPECT_LE(natural, 520);

        // Choosing and reopening leave the rules and the report alone.
        c.scale->set_text("200");
        c.ppi->set_text("300");
        c.type->set_text("9");
        c.line->set_text("0.25");
        c.margin->set_text("3");
        c.cmyk->set_text("320");
        c.check();
        ASSERT_TRUE(c.findings->get_row_at_index(0));
        auto const rules = c.rules();
        auto const counts = c.counts->get_text();
        c.open();
        ASSERT_EQ(c.choice->get_model()->get_n_items(), 2u);
        c.choice->set_selected(0);
        EXPECT_FALSE(c.apply->get_sensitive() || c.values->get_visible());
        c.choice->set_selected(1);
        EXPECT_TRUE(c.apply->get_sensitive() && c.values->get_visible());
        EXPECT_NE(c.values->get_text().raw().find("457"), std::string::npos);
        c.saved->popdown();
        c.open();
        EXPECT_EQ(c.choice->get_selected(), 1u);
        EXPECT_EQ(c.rules(), rules);
        EXPECT_EQ(c.counts->get_text(), counts);
        EXPECT_TRUE(c.findings->get_row_at_index(0));

        // Apply takes all five, also the checks that are off, and asks for another check.
        c.click(c.apply);
        settle();
        c.expect_limits(457, 7.5, .07, 0, 0);
        EXPECT_DOUBLE_EQ(c.scale->get_value(), 200);
        EXPECT_FALSE(c.bleed->get_active());
        EXPECT_TRUE(c.counts->get_text().empty() && !c.findings->get_row_at_index(0));
        EXPECT_NE(c.status->get_text().raw().find(name), std::string::npos);
        EXPECT_FALSE(c.saved->get_popover()->get_visible());
        EXPECT_EQ(window->get_focus(), c.recheck);
        c.check();
        EXPECT_FALSE(c.counts->get_text().empty() || c.findings->get_row_at_index(0));

        // The same limits again change nothing, so the report is still good.
        c.open();
        c.click(c.apply);
        EXPECT_FALSE(c.counts->get_text().empty() || c.note->get_text().empty());

        // It replaces unfinished text even over the same value, but not that of the scale.
        c.ppi->set_text("");
        c.check();
        EXPECT_TRUE(c.ppi->has_css_class("error"));
        c.cmyk->set_text("401");
        c.margin->set_text("100000.01");
        c.click(c.apply);
        c.expect_limits(457, 7.5, .07, 0, 0);
        c.scale->set_text("100001");
        c.check();
        c.line->set_text("0");
        c.click(c.apply);
        c.expect_limits(457, 7.5, .07, 0, 0);
        EXPECT_EQ(c.scale->get_text(), "100001");
        EXPECT_TRUE(c.scale->has_css_class("error"));

        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_TRUE(prefs->getBool(pdf_bleed, false));
        EXPECT_TRUE(PreflightLimits::current(sets[0]));
        EXPECT_EQ(PreflightLimits::list().size(), 1u);
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, SavingLimitsRejectsUnfinishedTextAndUsedNames)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    clear_limit_sets();
    auto doc = thin_line();
    ASSERT_TRUE(doc);
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        LimitControls c;
        ASSERT_NO_FATAL_FAILURE(c.find(*window));
        for (auto const &[field, bad] : {std::pair{c.ppi, ""}, {c.type, ""}, {c.line, "0"},
                                         {c.margin, "100000.01"}, {c.cmyk, "401"}}) {
            SCOPED_TRACE(field->get_name().raw());
            auto const good = field->get_text();
            auto const value = field->get_value();
            c.open();
            c.name->set_text("Mine");
            field->set_text(bad);
            c.click(c.save);
            settle();
            // The adjustment is still valid, but it isn't what the field says.
            EXPECT_TRUE(PreflightLimits::list().empty());
            EXPECT_DOUBLE_EQ(field->get_value(), value);
            EXPECT_EQ(field->get_text(), bad);
            EXPECT_TRUE(field->has_css_class("error"));
            EXPECT_TRUE(UI::contains_focus(*field));
            EXPECT_FALSE(c.saved->get_popover()->get_visible());
            EXPECT_EQ(c.name->get_text(), "Mine");
            field->set_text(good);
            EXPECT_FALSE(field->has_css_class("error"));
        }
        // A third decimal is not rounded into a set.
        c.open();
        c.line->set_text("0.123");
        c.click(c.save);
        settle();
        EXPECT_TRUE(PreflightLimits::list().empty());
        EXPECT_TRUE(c.line->has_css_class("error") && UI::contains_focus(*c.line));
        EXPECT_FALSE(c.saved->get_popover()->get_visible());
        EXPECT_EQ(c.line->get_text(), "0.123");
        c.line->set_text("0.25");
        c.open();
        for (auto const &bad : {std::string(), std::string("  "), std::string(PreflightLimits::MAX_NAME + 1, 'x')}) {
            c.name->set_text(bad);
            c.click(c.save);
            EXPECT_TRUE(PreflightLimits::list().empty() && !c.note->get_text().empty());
        }

        // Nothing is saved while the document is being checked.
        c.name->set_text("Mine");
        c.click(c.recheck);
        EXPECT_FALSE(c.saved->get_sensitive() || c.saved->get_popover()->get_visible());
        c.click(c.save);
        EXPECT_TRUE(PreflightLimits::list().empty());
        settle();
        EXPECT_TRUE(c.saved->get_sensitive());

        // Saving keeps the report. The same name can't be used again, whatever its case.
        ASSERT_FALSE(c.counts->get_text().empty());
        c.click(c.save);
        EXPECT_FALSE(c.counts->get_text().empty());
        auto const sets = PreflightLimits::list();
        ASSERT_EQ(sets.size(), 1u);
        c.ppi->set_text("300");
        c.name->set_text(" MINE ");
        c.click(c.save);
        EXPECT_FALSE(c.note->get_text().empty());
        EXPECT_EQ(c.name->get_text(), " MINE ");
        EXPECT_EQ(PreflightLimits::list().size(), 1u);
        EXPECT_TRUE(PreflightLimits::current(sets[0]));
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

TEST(PreflightWindowTest, DeletingLimitsNeedsAnAnswerAndTheSameRecord)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_window();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    clear_limit_sets();
    auto doc = thin_line();
    ASSERT_TRUE(doc);
    {
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto cleanup = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        show_preflight(desktop);
        settle();
        auto window = visible_preflight();
        ASSERT_TRUE(window);
        LimitControls c;
        ASSERT_NO_FATAL_FAILURE(c.find(*window));
        // As if from another window, after this one was opened.
        auto store = [](char const *name, double ppi) {
            Preflight::Policy limits;
            limits.minimum_ppi = ppi;
            PreflightLimits::Preset set;
            EXPECT_EQ(PreflightLimits::save_as(name, limits, set), PreflightLimits::Result::Saved);
            return set;
        };
        auto const first = store("First", 200);
        auto second = store("Second", 250);
        auto const rules = c.rules();
        auto const counts = c.counts->get_text();
        ASSERT_FALSE(counts.empty());
        c.open();
        ASSERT_EQ(c.choice->get_model()->get_n_items(), 3u);
        auto ask = [&](unsigned row) {
            c.choice->set_selected(row);
            c.click(c.remove);
            EXPECT_TRUE(c.question->get_visible());
        };
        auto expect_both = [&] {
            EXPECT_FALSE(c.question->get_visible());
            // Without a question there is nothing to confirm.
            c.click(c.confirm);
            EXPECT_TRUE(PreflightLimits::current(first) && PreflightLimits::current(second));
        };

        // Cancel, another choice and closing the popover all keep the sets.
        ask(1);
        c.click(c.cancel);
        expect_both();
        ask(1);
        c.choice->set_selected(2);
        expect_both();
        ask(1);
        c.saved->popdown();
        c.open();
        expect_both();

        ask(1);
        c.click(c.confirm);
        EXPECT_FALSE(PreflightLimits::current(first));
        EXPECT_TRUE(PreflightLimits::current(second));
        ASSERT_EQ(c.choice->get_model()->get_n_items(), 2u);
        EXPECT_EQ(c.choice->get_selected(), 0u);
        EXPECT_FALSE(c.question->get_visible() || c.remove->get_sensitive());

        // Reuse the place and even the name of the set that is on show, for other limits.
        store("Filler", 100);
        auto reuse = [&](double ppi) {
            auto const slot = second.slot;
            ASSERT_TRUE(PreflightLimits::erase(second));
            second = store("Second", ppi);
            ASSERT_EQ(second.slot, slot);
        };
        c.choice->set_selected(1);
        ASSERT_NO_FATAL_FAILURE(reuse(400));
        c.click(c.apply);
        EXPECT_EQ(c.choice->get_selected(), 0u);
        EXPECT_FALSE(c.apply->get_sensitive() || c.note->get_text().empty());
        ASSERT_EQ(c.choice->get_model()->get_n_items(), 3u);
        ask(2);
        ASSERT_NO_FATAL_FAILURE(reuse(450));
        c.click(c.confirm);
        EXPECT_TRUE(PreflightLimits::current(second));
        EXPECT_FALSE(c.question->get_visible() || c.note->get_text().empty());
        EXPECT_EQ(PreflightLimits::list().size(), 2u);

        // A set that is gone when the list opens again is no longer chosen.
        c.choice->set_selected(2);
        c.saved->popdown();
        ASSERT_TRUE(PreflightLimits::erase(second));
        c.open();
        EXPECT_EQ(c.choice->get_selected(), 0u);
        EXPECT_FALSE(c.apply->get_sensitive() || c.note->get_text().empty());

        // None of this touched the rules or the report.
        EXPECT_EQ(c.rules(), rules);
        EXPECT_EQ(c.counts->get_text(), counts);
    }
    settle();
    EXPECT_FALSE(visible_preflight());
}

} // namespace
} // namespace Inkscape::UI::Dialog
