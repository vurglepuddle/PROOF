// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <string>
#include <glibmm/main.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/expander.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/textbuffer.h>
#include <gtkmm/textview.h>
#include <gtkmm/window.h>

#include "desktop.h"
#include "document.h"
#include "inkscape.h"
#include "object/sp-item.h"
#include "preferences.h"
#include "selection.h"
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
        if (!Application::exists()) Application::create(false);
        gtk_init();
        Gtk::init_gtkmm_internals();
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
        line->set_text("0.07");
        reject(*margin, "100000.01", true);
        // Exercise validation independently of GTK filtering extra keystrokes.
        margin->set_numeric(false);
        reject(*margin, "0.001", true);
        margin->set_text("0.01");
        margin->set_numeric(true);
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

} // namespace
} // namespace Inkscape::UI::Dialog
