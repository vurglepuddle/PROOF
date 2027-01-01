// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Refreshing stroke controls and leaving untouched entries must not edit the document.
 * GTK needs a display. Opt in with INKSCAPE_TEST_GUI=1. The mapped pattern
 * chooser also requires PROOF_SHOW_WINDOWS=1.
 */

#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include <glibmm/main.h>
#include <glibmm/i18n.h>
#include <gtest/gtest.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/flowbox.h>
#include <gtkmm/scale.h>
#include <gtkmm/gridview.h>
#include <gtkmm/image.h>
#include <gtkmm/init.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/singleselection.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

#include "desktop.h"
#include "desktop-test-application.h"
#include "desktop-style.h"
#include "display/control/canvas-item-drawing.h"
#include "display/drawing.h"
#include "message-stack.h"
#include "helper/stock-items.h"
#include "pattern-manipulation.h"
#include "document.h"
#include "document-undo.h"
#include "extension/init.h"
#include "inkscape.h"
#include "object/sp-clippath.h"
#include "object/sp-item.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-namedview.h"
#include "object/sp-object.h"
#include "object/sp-radial-gradient.h"
#include "object/sp-stop.h"
#include "spot-ink.h"
#include "preferences.h"
#include "selection.h"
#include "style.h"
#include "text-editing.h"
#include "svg/svg.h"
#include "ui/tools/dropper-tool.h"
#include "ui/tools/freehand-base.h"
#include "ui/tools/text-tool.h"
#include "ui/widget/creation-paint.h"
#include "ui/widget/creation-pattern.h"
#include "ui/widget/gradient-editor.h"
#include "ui/widget/gradient-with-stops.h"
#include "ui/widget/paint-popover-manager.h"
#include "ui/widget/paint-switch.h"
#include "ui/widget/swatch-editor.h"
#include "ui/widget/pattern-editor.h"
#include "ui/widget/selection-paint.h"
#include "ui/widget/dash-selector.h"
#include "ui/widget/events/canvas-event.h"
#include "ui/widget/fill-stroke-controls.h"
#include "ui/widget/generic/spin-button.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/ink-property-grid.h"
#include "ui/widget/paint-attribute.h"
#include "ui/widget/selected-style.h"
#include "ui/widget/stroke-options.h"
#include "ui/widget/stroke-style.h"
#include "ui/widget/unit-menu.h"
#include "util/scope_exit.h"
#include "xml/document.h"
#include "xml/repr.h"

using namespace Inkscape;
using namespace Inkscape::UI::Widget;

namespace {

void pump()
{
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 500 && context->pending(); ++i) {
        context->iteration(false);
    }
}

template <typename T>
std::vector<T *> collect(Gtk::Widget &widget)
{
    std::vector<T *> result;
    if (auto match = dynamic_cast<T *>(&widget)) result.push_back(match);
    for (auto child = widget.get_first_child(); child; child = child->get_next_sibling()) {
        auto matches = collect<T>(*child);
        result.insert(result.end(), matches.begin(), matches.end());
    }
    return result;
}

void leave_entry(InkSpinButton &spin)
{
    auto entries = collect<Gtk::Entry>(spin);
    ASSERT_EQ(entries.size(), 1u);
    entries.front()->set_visible(true);
    auto controllers = gtk_widget_observe_controllers(spin.gobj());
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_FOCUS(controller)) {
            g_signal_emit_by_name(controller, "leave");
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
}

class StrokeStyleTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto gui = std::getenv("INKSCAPE_TEST_GUI");
        if (!gui || std::string(gui) != "1") {
            GTEST_SKIP() << "GTK widget test: set INKSCAPE_TEST_GUI=1 (no windows are opened)";
        }
        static bool const initialized = [] {
            init_desktop_test_application("StrokeStyleTest");
            register_all();
            Extension::init();
            return true;
        }();
        (void)initialized;
    }
};

class DashSelectorTest : public StrokeStyleTest, public ::testing::WithParamInterface<bool> {};

TEST_P(DashSelectorTest, RefreshIsSilent)
{
    DashSelector selector(GetParam());
    unsigned changes = 0;
    selector.changed_signal.connect([&](auto) { ++changes; });

    for (int i = 0; i < 3; ++i) {
        selector.set_dash_pattern({1, 2, 3, 4}, 0.123456789);
        selector.set_dash_pattern({3, 7}, 2.7654321);
        selector.set_dash_pattern({}, 0);
        pump();
        EXPECT_TRUE(selector.get_dash_pattern().empty());
        EXPECT_EQ(selector.get_offset(), 0);
    }
    EXPECT_EQ(changes, 0u);
}

TEST_P(DashSelectorTest, ChoosingSolidEmitsOneDashChange)
{
    DashSelector selector(GetParam());
    selector.set_dash_pattern({1, 2, 3, 4}, 2.5);
    std::vector<DashSelector::Change> changes;
    selector.changed_signal.connect([&](auto change) { changes.push_back(change); });

    auto menu = dynamic_cast<Gtk::MenuButton *>(selector.get_first_child());
    ASSERT_TRUE(menu);
    ASSERT_TRUE(menu->get_popover());
    auto grids = collect<Gtk::GridView>(*menu->get_popover());
    ASSERT_EQ(grids.size(), 1u);
    auto selection = std::dynamic_pointer_cast<Gtk::SingleSelection>(grids.front()->get_model());
    ASSERT_TRUE(selection);
    selection->set_selected(0); // Solid in the dash palette.
    g_signal_emit_by_name(grids.front()->gobj(), "activate", 0u);

    EXPECT_EQ(changes, (std::vector<DashSelector::Change>{DashSelector::Dash}));
    EXPECT_TRUE(selector.get_dash_pattern().empty());
    EXPECT_EQ(selector.get_offset(), 0);
}

TEST_P(DashSelectorTest, EditingOffsetStillEmits)
{
    DashSelector selector(GetParam());
    selector.set_dash_pattern({1, 2, 3, 4}, 1.25);
    std::vector<DashSelector::Change> changes;
    selector.changed_signal.connect([&](auto change) { changes.push_back(change); });

    InkSpinButton *spin = nullptr;
    if (GetParam()) {
        auto menu = dynamic_cast<Gtk::MenuButton *>(selector.get_first_child());
        ASSERT_TRUE(menu);
        ASSERT_TRUE(menu->get_popover());
        auto spins = collect<InkSpinButton>(*menu->get_popover());
        ASSERT_EQ(spins.size(), 1u);
        spin = spins.front();
    } else {
        spin = dynamic_cast<InkSpinButton *>(selector.get_last_child());
    }
    ASSERT_TRUE(spin);
    spin->set_value(2.5);
    EXPECT_EQ(changes, (std::vector<DashSelector::Change>{DashSelector::Offset}));
    EXPECT_EQ(selector.get_offset(), 2.5);
}

INSTANTIATE_TEST_SUITE_P(Layouts, DashSelectorTest, ::testing::Bool());

TEST_F(StrokeStyleTest, UntouchedSpinEntryPreservesFullPrecision)
{
    InkSpinButton spin;
    spin.set_digits(2);
    spin.set_value(1.23456789);
    unsigned changes = 0;
    spin.signal_value_changed().connect([&](double) { ++changes; });

    leave_entry(spin);
    EXPECT_DOUBLE_EQ(spin.get_value(), 1.23456789);
    EXPECT_EQ(changes, 0u);
}

TEST_F(StrokeStyleTest, EditedSpinEntryStillCommits)
{
    InkSpinButton spin;
    spin.set_value(1.23456789);
    auto entries = collect<Gtk::Entry>(spin);
    ASSERT_EQ(entries.size(), 1u);
    unsigned changes = 0;
    spin.signal_value_changed().connect([&](double) { ++changes; });
    entries.front()->set_text("2 + 0.75");

    leave_entry(spin);
    EXPECT_DOUBLE_EQ(spin.get_value(), 2.75);
    EXPECT_EQ(changes, 1u);
}

TEST_F(StrokeStyleTest, WidthUnitsAreDisplayOnlyAndSurviveMixedWidthsAndHairlines)
{
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100"
           xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
           xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
        <sodipodi:namedview inkscape:document-units="mm"/>
        <path id="fixed" d="M0 10H80" style="stroke:#123;stroke-width:8;vector-effect:non-scaling-stroke"/>
        <path id="wide" d="M0 30H80" style="stroke:#123;stroke-width:12;stroke-dasharray:3,7"/>
        <path id="narrow" d="M0 50H80" style="stroke:#123;stroke-width:4"/>
        <path id="hair" d="M0 70H80" style="stroke:#123;stroke-width:1;vector-effect:non-scaling-stroke;
                                            -inkscape-stroke:hairline"/>
      </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto selection = desktop.getSelection();
    auto fixed = doc->getObjectById("fixed");
    auto hair = doc->getObjectById("hair");
    ASSERT_TRUE(fixed && fixed->style->vector_effect.stroke && hair && hair->style->stroke_extensions.hairline);
    selection->set(fixed);

    // StrokeStyle checks whether its containing dialog is showing, four levels up.
    Gtk::Box container, page, stack, row;
    StrokeStyle panel;
    container.append(page);
    page.append(stack);
    stack.append(row);
    row.append(panel);
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();
    UnitMenu *unit = nullptr;
    for (auto menu : collect<UnitMenu>(panel)) {
        if (menu->get_item_count() && menu->get_string(menu->get_item_count() - 1) == _("Hairline")) unit = menu;
    }
    ASSERT_TRUE(unit);
    ASSERT_EQ(unit->getUnitAbbr(), "mm");
    auto spins = collect<SpinButton>(*unit->get_parent());
    ASSERT_EQ(spins.size(), 1u);
    auto width = spins.front();

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    Preferences::get()->setString("/options/units/stroke", "in");
    EXPECT_EQ(unit->getUnitAbbr(), "in");
    EXPECT_NEAR(width->get_value(), 8.0 / 96, 1e-5);
    unit->setUnit("pt");
    Preferences::get()->setString("/options/units/stroke", "px");
    pump();
    EXPECT_EQ(unit->getUnitAbbr(), "pt");
    EXPECT_NEAR(width->get_value(), 6.0, 1e-5);
    EXPECT_TRUE(fixed->style->vector_effect.stroke);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);

    selection->set(doc->getObjectById("wide"));
    selection->add(doc->getObjectById("narrow"));
    panel.selectionChangedCB();
    EXPECT_EQ(unit->getUnitAbbr(), "%");
    EXPECT_EQ(width->get_value(), 100.0);
    selection->set(fixed);
    panel.selectionChangedCB();
    EXPECT_EQ(unit->getUnitAbbr(), "pt");
    EXPECT_NEAR(width->get_value(), 6.0, 1e-5);

    selection->set(hair);
    panel.selectionChangedCB();
    EXPECT_FALSE(width->get_sensitive());
    selection->set(doc->getObjectById("wide"));
    panel.selectionChangedCB();
    panel.selectionModifiedCB(SP_OBJECT_STYLE_MODIFIED_FLAG);
    EXPECT_TRUE(width->get_sensitive());
    EXPECT_EQ(unit->getUnitAbbr(), "pt");
    EXPECT_NEAR(width->get_value(), 9.0, 1e-5);
    unit->setUnit("mm");
    pump();
    EXPECT_NEAR(width->get_value(), 12 * 25.4 / 96, 1e-5);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    // Explicitly leaving Hairline still edits the mode, in one undo.
    selection->set(hair);
    panel.selectionChangedCB();
    unit->setUnit("pt");
    doc->ensureUpToDate();
    EXPECT_FALSE(hair->style->stroke_extensions.hairline);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_TRUE(hair->style->stroke_extensions.hairline);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(StrokeStyleTest, StrokeOptionsRefreshIsSilentAndDoesNotMultiplyHandlers)
{
    StrokeOptions options;
    unsigned joins = 0, caps = 0, miters = 0, orders = 0;
    options._join_changed.connect([&](auto) { ++joins; });
    options._cap_changed.connect([&](auto) { ++caps; });
    options._miter_changed.connect([&](auto) { ++miters; });
    options._order_changed.connect([&](auto) { ++orders; });

    SPStyle style;
    for (int i = 0; i < 3; ++i) {
        style.clear();
        style.mergeString("stroke-miterlimit:7.123456;stroke-linejoin:round;stroke-linecap:square;paint-order:stroke fill markers");
        options.update_widgets(style);
        style.clear();
        style.mergeString("stroke-miterlimit:4;stroke-linejoin:miter;stroke-linecap:butt;paint-order:normal");
        options.update_widgets(style);
    }
    EXPECT_EQ(joins, 0u);
    EXPECT_EQ(caps, 0u);
    EXPECT_EQ(miters, 0u);
    EXPECT_EQ(orders, 0u);

    auto spins = collect<InkSpinButton>(options);
    ASSERT_EQ(spins.size(), 1u);
    spins.front()->set_value(8);
    EXPECT_EQ(miters, 1u);
    auto paint_orders = collect<PaintOrderWidget>(options);
    ASSERT_EQ(paint_orders.size(), 1u);
    paint_orders.front()->signal_values_changed().emit();
    EXPECT_EQ(orders, 1u);
}

TEST_F(StrokeStyleTest, CompactWidthUnitsLeaveDashesAndNonScalingStrokesAlone)
{
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100"
           xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
           xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
        <sodipodi:namedview inkscape:document-units="mm"/>
        <path id="dashed" d="M0 10H80"
          style="stroke:#123;stroke-width:8.1234567;stroke-dasharray:3,7;stroke-dashoffset:0.321987;vector-effect:non-scaling-stroke"/>
        <path id="hair" d="M0 40H80"
          style="stroke:#123;stroke-width:1;vector-effect:non-scaling-stroke;-inkscape-stroke:hairline"/>
      </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(doc.get());
    paint.set_desktop(&desktop);
    auto detach = scope_exit([&] { paint.set_desktop(nullptr); });
    auto dashed = doc->getObjectById("dashed");
    auto hair = doc->getObjectById("hair");
    ASSERT_TRUE(dashed && dashed->style->vector_effect.stroke && hair && hair->style->stroke_extensions.hairline);
    paint.update_from_object(dashed);
    pump();
    auto units = collect<UnitMenu>(grid);
    ASSERT_EQ(units.size(), 1u);
    auto unit = units.front();
    ASSERT_EQ(unit->getUnitAbbr(), "mm");
    auto spins = collect<InkSpinButton>(*unit->get_parent());
    ASSERT_FALSE(spins.empty());
    auto width = spins.front();
    ASSERT_NEAR(width->get_value(), 8.1234567 * 25.4 / 96, 1e-5);

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    Preferences::get()->setString("/options/units/stroke", "in");
    EXPECT_EQ(unit->getUnitAbbr(), "in");
    EXPECT_NEAR(width->get_value(), 8.1234567 / 96, 1e-5);
    unit->setUnit("pt");
    Preferences::get()->setString("/options/units/stroke", "px");
    pump();
    EXPECT_EQ(unit->getUnitAbbr(), "pt");
    EXPECT_NEAR(width->get_value(), 8.1234567 * 0.75, 1e-5);
    EXPECT_TRUE(dashed->style->vector_effect.stroke);
    paint.update_from_object(hair);
    EXPECT_FALSE(width->get_sensitive());
    paint.update_from_object(dashed);
    EXPECT_EQ(unit->getUnitAbbr(), "pt");
    EXPECT_NEAR(width->get_value(), 8.1234567 * 0.75, 1e-5);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    // An explicit choice to leave Hairline is an edit, even for the same previous unit.
    paint.update_from_object(hair);
    unit->setUnit("pt");
    doc->ensureUpToDate();
    EXPECT_FALSE(hair->style->stroke_extensions.hairline);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_TRUE(hair->style->stroke_extensions.hairline);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(StrokeStyleTest, WidthExpressionsProtectArtworkInBothEditors)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setString("/options/units/stroke", "pt");
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <path id="wide" d="M0 10H80" style="stroke:#123;stroke-width:8;stroke-dasharray:3,7;stroke-dashoffset:1"/>
        <path id="narrow" d="M0 30H80" style="stroke:#123;stroke-width:4"/>
      </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto wide = doc->getObjectById("wide");
    auto narrow = doc->getObjectById("narrow");
    ASSERT_TRUE(wide && narrow);
    auto selection = desktop.getSelection();
    selection->set(wide);
    StrokeStyle panel;
    panel.setDesktop(&desktop);
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(doc.get());
    paint.set_desktop(&desktop);
    auto detach = scope_exit([&] { paint.set_desktop(nullptr); panel.setDesktop(nullptr); });
    paint.update_from_object(wide);
    pump();

    auto width_field = [](Gtk::Widget &root) -> InkSpinButton * {
        for (auto menu : collect<UnitMenu>(root)) {
            if (!menu->get_item_count() || menu->get_string(menu->get_item_count() - 1) != _("Hairline")) continue;
            auto spins = collect<InkSpinButton>(*menu->get_parent());
            if (!spins.empty()) return spins.front();
        }
        return nullptr;
    };
    auto full = width_field(panel);
    auto compact = width_field(grid);
    ASSERT_TRUE(full && compact);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    for (auto spin : {full, compact}) {
        SCOPED_TRACE(spin == full ? "Stroke style" : "Compact");
        ASSERT_NEAR(spin->get_value(), 6, 1e-5);
        auto entries = collect<Gtk::Entry>(*spin);
        ASSERT_EQ(entries.size(), 1u);
        auto entry = entries.front();
        for (auto input : {"6*", "6/", "6+", "6:", "2^", "1/0", "4mm * 3px", "4ptx", "20%", "-1", "1000001"}) {
            SCOPED_TRACE(input);
            entry->set_visible(true);
            entry->set_text(input);
            g_signal_emit_by_name(entry->gobj(), "activate");
            EXPECT_EQ(entry->get_text(), input);
            EXPECT_NEAR(spin->get_value(), 6, 1e-5);
            EXPECT_EQ(desktop.messageStack()->currentMessageType(), WARNING_MESSAGE);
            leave_entry(*spin);
            EXPECT_NEAR(spin->get_value(), 6, 1e-5);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        }
    }
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    auto edit = [&](InkSpinButton &spin, char const *input) {
        auto entries = collect<Gtk::Entry>(spin);
        ASSERT_EQ(entries.size(), 1u);
        entries.front()->set_text(input);
        leave_entry(spin);
        doc->ensureUpToDate();
    };
    edit(*compact, "1/8 in + 3 pt");
    EXPECT_NEAR(wide->style->stroke_width.computed, 16, 1e-5);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_NEAR(wide->style->stroke_width.computed, 8, 1e-5);

    selection->set(narrow);
    panel.selectionChangedCB();
    edit(*full, "2^3:2");
    EXPECT_NEAR(narrow->style->stroke_width.computed, 4 * 96. / 72, 1e-5);
    edit(*full, "0");
    EXPECT_DOUBLE_EQ(narrow->style->stroke_width.computed, 0);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();

    selection->set(wide);
    selection->add(narrow);
    panel.selectionChangedCB();
    ASSERT_DOUBLE_EQ(full->get_value(), 100);
    edit(*full, "2 mm");
    EXPECT_DOUBLE_EQ(full->get_value(), 100);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    edit(*full, "100% / 2");
    EXPECT_NEAR(wide->style->stroke_width.computed, 4, 1e-5);
    EXPECT_NEAR(narrow->style->stroke_width.computed, 2, 1e-5);
    EXPECT_DOUBLE_EQ(full->get_value(), 100);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(StrokeStyleTest, WidthEditReportsChangedCloneSpacingOnItsOwnDesktop)
{
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='260' height='100'>"
        "<defs><path id='source' d='M10 10H180' stroke='black' stroke-width='4' stroke-dasharray='12,5'/></defs>"
        "<use id='copy' xlink:href='#source'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    SPDesktop other(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    INKSCAPE.add_desktop(&other);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&other); INKSCAPE.remove_desktop(&desktop); });
    auto copy = doc->getObjectById("copy");
    ASSERT_TRUE(copy);
    desktop.getSelection()->set(copy);
    int messages = 0, elsewhere = 0;
    auto first = desktop.messageStack()->connectChanged([&](MessageType type, char const *) {
        if (type == WARNING_MESSAGE) ++messages;
    });
    auto second = other.messageStack()->connectChanged([&](MessageType type, char const *) {
        if (type == WARNING_MESSAGE) ++elsewhere;
    });
    auto disconnect = scope_exit([&] { first.disconnect(); second.disconnect(); });
    auto set_width = [&](char const *width) {
        auto css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, "stroke-width", width);
        sp_desktop_set_style(&desktop, css);
        sp_repr_css_attr_unref(css);
        doc->ensureUpToDate();
    };

    Preferences::get()->setBool("/options/dash/scale", true);
    set_width("8");
    EXPECT_EQ(messages, 0);
    Preferences::get()->setBool("/options/dash/scale", false);
    set_width("8");
    EXPECT_EQ(messages, 0);
    set_width("12");
    EXPECT_EQ(messages, 1);
    EXPECT_EQ(desktop.messageStack()->currentMessageType(), WARNING_MESSAGE);
    EXPECT_STREQ(desktop.messageStack()->currentMessage(),
                 _("A clone’s dashes scaled with its stroke. Undo the width change to restore the spacing."));
    set_width("16");
    EXPECT_EQ(messages, 1);
    EXPECT_EQ(elsewhere, 0);
}

TEST_F(StrokeStyleTest, FixedCloneDashesRoundTripInBothEditors)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/options/dash/scale", false);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
        "xmlns:proof='urn:x-proof:document:1' width='240' height='100'>"
        "<defs><path id='source' d='M10 10H80' stroke-width='4'/></defs>"
        "<use id='copy' xlink:href='#source' transform='scale(2)' proof:even-stroke='true' proof:stroke-scale='2' "
        "style='stroke:#123;stroke-dasharray:6,2.5;stroke-dashoffset:-1.5'/>"
        "<path id='plain' d='M10 30H80' style='stroke:#123;stroke-width:2;stroke-dasharray:8,4;stroke-dashoffset:2'/>"
        "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto plain = doc->getObjectById("plain");
    auto copy = doc->getObjectById("copy");
    auto source = doc->getObjectById("source");
    ASSERT_TRUE(plain && copy && source);
    desktop.getSelection()->set(plain);
    StrokeStyle panel;
    panel.setDesktop(&desktop);
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(doc.get());
    paint.set_desktop(&desktop);
    auto detach = scope_exit([&] { paint.set_desktop(nullptr); panel.setDesktop(nullptr); });
    auto full = collect<DashSelector>(panel);
    auto compact = collect<DashSelector>(grid);
    ASSERT_EQ(full.size(), 1u);
    ASSERT_EQ(compact.size(), 1u);
    auto check = [&](SPObject *object, std::vector<double> const &pattern, double phase) {
        doc->ensureUpToDate();
        desktop.getSelection()->set(object);
        panel.selectionChangedCB();
        paint.update_from_object(object);
        pump();
        for (auto editor : {full.front(), compact.front()}) {
            EXPECT_EQ(editor->get_dash_pattern(), pattern);
            EXPECT_EQ(editor->get_offset(), phase);
        }
    };

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    check(plain, {8, 4}, 2);
    // Keep local units across the geometric transform, with the pen factor included.
    check(copy, {12, 5}, -3);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    full.front()->set_dash_pattern({14, 8}, -4);
    full.front()->changed_signal.emit(DashSelector::Dash);
    // New artwork gets the geometric scale without the instance's private compensation.
    SPStyle current;
    current.mergeCSS(desktop.current);
    EXPECT_EQ(current.stroke_dashoffset.computed, -8);
    check(copy, {14, 8}, -4);
    compact.front()->set_dash_pattern({16, 6}, -2);
    compact.front()->changed_signal.emit(DashSelector::Dash);
    check(copy, {16, 6}, -2);
    ASSERT_EQ(copy->style->stroke_dasharray.values.size(), 2u);
    EXPECT_EQ(copy->style->stroke_dasharray.values[0].computed, 8);
    EXPECT_EQ(copy->style->stroke_dasharray.values[1].computed, 3);
    EXPECT_EQ(copy->style->stroke_dashoffset.computed, -1);
    EXPECT_TRUE(source->style->stroke_dasharray.values.empty());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(copy, {14, 8}, -4);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(copy, {12, 5}, -3);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(StrokeStyleTest, CompactAndStatusUnitsFollowRulersAndReplacementWithoutLosingLocalChoices)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    constexpr auto path = "/options/units/stroke";
    prefs->setString(path, "");
    constexpr std::string_view svg =
        "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='100'>"
        "<path id='pen' d='M0 20H80' style='stroke:#123;stroke-width:12;stroke-dasharray:3,7'/></svg>";
    auto first = SPDocument::createNewDocFromMem(svg);
    auto next = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(first && next);
    first->getNamedView()->setDisplayUnit("mm");
    next->getNamedView()->setDisplayUnit("cm");
    first->ensureUpToDate();
    next->ensureUpToDate();

    SPDesktop desktop(first->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    struct StrokeStatus : SelectedStyle {
        using SelectedStyle::on_popup_units;
        using SelectedStyle::stroke_width;
    } status;
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(first.get());
    paint.set_desktop(&desktop);
    status.setDesktop(&desktop);
    auto detach = scope_exit([&] { paint.set_desktop(nullptr); status.setDesktop(nullptr); });
    auto pen = first->getObjectById("pen");
    desktop.getSelection()->set(pen);
    paint.update_from_object(pen);
    pump();
    auto menus = collect<UnitMenu>(grid);
    ASSERT_EQ(menus.size(), 1u);
    auto unit = menus.front();
    auto spins = collect<InkSpinButton>(*unit->get_parent());
    ASSERT_FALSE(spins.empty());
    auto check = [&](char const *abbr, double value) {
        SCOPED_TRACE(abbr);
        ASSERT_TRUE(status._sw_unit);
        EXPECT_EQ(status._sw_unit->abbr, abbr);
        EXPECT_NE(status.stroke_width->get_tooltip_text().raw().find(abbr), std::string::npos);
        EXPECT_NEAR(status.current_stroke_width, value, 1e-5);
        EXPECT_EQ(unit->getUnitAbbr(), abbr);
        EXPECT_NEAR(spins.front()->get_value(), value, 1e-5);
    };
    check("mm", 3.175);
    auto entries = collect<Gtk::Entry>(*spins.front());
    ASSERT_EQ(entries.size(), 1u);
    auto const previous = entries.front()->get_text();
    entries.front()->set_text("6+");
    first->getNamedView()->toggleShowGuides();
    first->ensureUpToDate();
    EXPECT_EQ(entries.front()->get_text(), "6+");
    entries.front()->set_text(previous);
    first->getNamedView()->setDisplayUnit("in");
    first->ensureUpToDate();
    check("in", .125);

    // A change of object type can temporarily detach an attributes panel.
    status.on_popup_units(Util::UnitTable::get().getUnit("pt"));
    unit->setUnit("pt");
    paint.set_desktop(nullptr);
    prefs->setString(path, "px");
    paint.set_desktop(&desktop);
    first->getNamedView()->setDisplayUnit("cm");
    first->ensureUpToDate();
    check("pt", 9);

    // Replace the document in the same desktop, with the same ruler setting.
    desktop.getSelection()->clear();
    paint.update_from_object(nullptr);
    desktop.setDocument(next.get());
    paint.set_document(next.get());
    pen = next->getObjectById("pen");
    desktop.getSelection()->set(pen);
    paint.update_from_object(pen);
    pump();
    check("px", 12);
    auto const before = sp_repr_save_buf(next->getReprDoc());
    prefs->setString(path, "");
    check("cm", .3175);
    prefs->setString(path, "pt");
    check("pt", 9);
    EXPECT_EQ(sp_repr_save_buf(next->getReprDoc()), before);
    prefs->setString(path, "");
    next->getNamedView()->setDisplayUnit("mm");
    next->ensureUpToDate();
    check("mm", 3.175);
}

TEST_F(StrokeStyleTest, StatusWidthClearsStaleMeasurementsAndGesturesOnDeselectAndHairline)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setString("/options/units/stroke", "px");
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <path id="wide" d="M0 10H80" style="stroke:#123;stroke-width:12"/>
        <path id="bare" d="M0 30H80" style="stroke:none;stroke-width:4"/>
        <path id="hair" d="M0 50H80"
          style="stroke:#123;stroke-width:1;vector-effect:non-scaling-stroke;-inkscape-stroke:hairline"/>
      </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    struct StrokeStatus : SelectedStyle {
        using SelectedStyle::stroke_width;
        using SelectedStyle::stroke_width_rotateable;
    } status;
    status.setDesktop(&desktop);
    auto detach = scope_exit([&] { status.setDesktop(nullptr); });
    auto selection = desktop.getSelection();
    auto wide = doc->getObjectById("wide");
    auto hair = doc->getObjectById("hair");
    ASSERT_TRUE(wide && hair && hair->style->stroke_extensions.hairline);
    selection->set(wide);
    pump();
    ASSERT_DOUBLE_EQ(status.current_stroke_width, 12);
    ASSERT_NE(status.stroke_width->get_tooltip_text().raw().find("px"), std::string::npos);

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    selection->clear();
    pump();
    EXPECT_TRUE(status.stroke_width->get_text().empty());
    EXPECT_EQ(status.stroke_width->get_tooltip_text(), _("Nothing selected"));
    EXPECT_DOUBLE_EQ(status.current_stroke_width, 0);

    // A selected object can have marker width even with stroke paint set to none.
    selection->set(doc->getObjectById("bare"));
    pump();
    ASSERT_DOUBLE_EQ(status.current_stroke_width, 4);
    auto drag = status.stroke_width_rotateable;
    drag->do_motion(.25, 3); // Alt starts a gesture without writing a width.
    selection->set(hair);
    pump();
    ASSERT_DOUBLE_EQ(status.current_stroke_width, 0);
    EXPECT_EQ(status.stroke_width->get_text(), _("Hairline"));
    EXPECT_EQ(status.stroke_width->get_tooltip_text(), _("Stroke width: Hairline"));
    EXPECT_TRUE(drag->get_sensitive()); // Ordinary click and preset menu remain available.
    drag->do_release(.25, 0); // A late release cannot apply the previous object's width.
    drag->do_scroll(1, 0);
    selection->clear();
    pump();
    drag->do_scroll(-1, 0);
    selection->set(wide);
    pump();
    EXPECT_DOUBLE_EQ(status.current_stroke_width, 12);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(StrokeStyleTest, StatusLastSetColorChangesOnlyItsOwnPaint)
{
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <rect id="box" x="10" y="10" width="40" height="30"
          style="fill:#123456;fill-opacity:0.6;stroke:#abcdef;stroke-opacity:0.4;stroke-width:3.25;opacity:0.7"/>
      </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    struct PaintStatus : SelectedStyle {
        using SelectedStyle::on_fill_lastused;
        using SelectedStyle::on_stroke_lastused;
    } status;
    status.setDesktop(&desktop);
    auto detach = scope_exit([&] { status.setDesktop(nullptr); });
    auto box = doc->getObjectById("box");
    ASSERT_TRUE(box);

    // Remember two colors as the last ones set, without applying them to anything.
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "fill", "device-cmyk(0.1234 0.2345 0.3456 0.0567)");
    sp_repr_css_set_property(css, "stroke", "device-cmyk(0.8765 0.0432 0.6543 0.1098)");
    sp_desktop_set_style(&desktop, css, false);
    sp_repr_css_attr_unref(css);
    desktop.getSelection()->set(box);
    pump();

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const others = [&] {
        auto const &style = *box->style;
        return std::vector<Glib::ustring>{style.fill_opacity.get_value(), style.stroke_opacity.get_value(),
                                          style.stroke_width.get_value(), style.opacity.get_value()};
    };
    auto const untouched = others();
    auto const check = [&](bool fill, std::vector<double> const &expected) {
        SCOPED_TRACE(fill ? "fill" : "stroke");
        auto const paint = [&](bool of_fill) { return box->style->getFillOrStroke(of_fill); };
        auto const other_paint = paint(!fill)->get_value();
        if (fill) status.on_fill_lastused();
        else status.on_stroke_lastused();
        doc->ensureUpToDate();
        ASSERT_TRUE(paint(fill)->isColor());
        auto const &color = paint(fill)->getColor();
        ASSERT_EQ(color.size(), expected.size());
        for (unsigned i = 0; i < expected.size(); ++i) EXPECT_NEAR(color[i], expected[i], 1e-6);
        EXPECT_EQ(paint(!fill)->get_value(), other_paint);
        EXPECT_EQ(others(), untouched);

        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        EXPECT_FALSE(DocumentUndo::undo(doc.get())); // A single undo step covers the whole change.
    };
    check(false, {0.8765, 0.0432, 0.6543, 0.1098});
    check(true, {0.1234, 0.2345, 0.3456, 0.0567});
}

/// What a command for one paint of an object leaves alone: the other paint, the opacities and the width.
std::vector<Glib::ustring> apart_from(SPObject &object, bool fill)
{
    auto &style = *object.style;
    return {style.getFillOrStroke(!fill)->get_value(), style.fill_opacity.get_value(), style.stroke_opacity.get_value(),
            style.stroke_width.get_value(), style.opacity.get_value()};
}

/// Offsets and colors of the gradient used for this paint, if any.
std::vector<std::pair<double, uint32_t>> gradient_stops(SPObject &object, bool fill)
{
    std::vector<std::pair<double, uint32_t>> stops;
    auto const &paint = *object.style->getFillOrStroke(fill);
    if (auto gradient = paint.isPaintserver() ? cast<SPGradient>(paint.href->getObject()) : nullptr) {
        gradient->ensureVector();
        for (auto const &stop : gradient->vector.stops) {
            stops.emplace_back(stop.offset, stop.color ? stop.color->toRGBA() : 0);
        }
    }
    return stops;
}

std::string gradient_art(std::string const &color)
{
    return "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
        "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' width='100' height='100'><defs>"
        "<linearGradient id='ramp'><stop offset='0' stop-color='" + color + "'/>"
        "<stop offset='0.25' stop-color='#ffff00' stop-opacity='0.5'/><stop offset='1' stop-color='#0000ff'/></linearGradient>"
        "<linearGradient id='glow'><stop offset='0' stop-color='#ffffff'/><stop offset='1' stop-color='" + color + "'/></linearGradient>"
        "<linearGradient id='solid' inkscape:swatch='solid'><stop offset='0' stop-color='#808080'/></linearGradient>"
        "<linearGradient id='placed' xlink:href='#ramp' gradientUnits='userSpaceOnUse' x1='0' y1='5' x2='20' y2='5'/>"
        "<radialGradient id='around' xlink:href='#glow' gradientUnits='userSpaceOnUse' cx='10' cy='5' fx='10' fy='5' r='10'/></defs>"
        "<rect id='source' width='20' height='10' style='fill:url(#placed);stroke:url(#around);stroke-width:2'/>"
        "<rect id='swatch' y='20' width='20' height='10' style='fill:url(#solid);stroke:url(#solid)'/>"
        "<rect id='bare' y='40' width='20' height='10' style='fill:none;stroke:none'/>"
        "<rect id='target' x='50' y='50' width='40' height='30' style='fill:#123456;fill-opacity:0.6;"
        "stroke:#654321;stroke-opacity:0.4;stroke-width:4;opacity:0.7'/></svg>";
}

TEST_F(StrokeStyleTest, PaintPopoverPicksOnceAndCannotPaintADifferentWindow)
{
    if (!std::getenv("PROOF_SHOW_WINDOWS")) GTEST_SKIP() << "Mapped color picker requires a private desktop";
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/tools/dropper/gradientdrag", false);
    auto one = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    auto two = SPDocument::createNewDocFromMem(gradient_art("#0000ff"));
    ASSERT_TRUE(one && two);
    one->ensureUpToDate();
    two->ensureUpToDate();
    auto target = cast<SPItem>(one->getObjectById("target"));
    auto other = cast<SPItem>(two->getObjectById("target"));
    ASSERT_TRUE(target && other);
    SPDesktop desktop(one->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    desktop.getSelection()->set(target);
    desktop.setTool("/tools/dropper");
    auto dropper = dynamic_cast<UI::Tools::DropperTool *>(desktop.getTool());
    ASSERT_TRUE(dropper);
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(one.get());
    paint.set_desktop(&desktop);
    paint.update_from_object(target);
    Gtk::Window window;
    window.set_child(grid);
    window.present();
    pump();
    auto close = scope_exit([&] {
        window.hide();
        window.unset_child();
        paint.update_from_object(nullptr);
        paint.set_desktop(nullptr);
        paint.set_document(nullptr);
        pump();
    });
    Gtk::MenuButton *menu = nullptr;
    for (auto button : collect<Gtk::MenuButton>(grid)) {
        if (button->get_tooltip_text() == _("Fill paint")) menu = button;
    }
    ASSERT_TRUE(menu);
    auto shared = PaintPopoverManager::get().get_switch(true);
    auto arm = [&] {
        menu->popup();
        pump();
        Gtk::Button *pick = nullptr;
        for (auto button : collect<Gtk::Button>(*shared)) {
            auto icon = gtk_button_get_icon_name(button->gobj());
            if (button->get_mapped() && icon && std::string_view(icon) == "color-picker") pick = button;
        }
        ASSERT_TRUE(pick);
        g_signal_emit_by_name(pick->gobj(), "clicked");
        pump();
        ASSERT_FALSE(dropper->onetimepick_signal.empty());
        ASSERT_FALSE(menu->get_popover()->get_visible());
    };
    auto sample = *Colors::Color::parse("#24a350");
    auto deliver = [&] {
        dropper->onetimepick_signal.emit(sample);
        dropper->onetimepick_signal.clear();
        pump();
    };
    DocumentUndo::setUndoSensitive(one.get(), true);
    DocumentUndo::clearUndo(one.get());
    auto original = target->style->fill.getColor().toRGBA();
    ASSERT_NO_FATAL_FAILURE(arm());
    deliver();
    EXPECT_EQ(target->style->fill.getColor().toRGBA(), sample.toRGBA());
    shared->get_flat_color_changed().emit(*Colors::Color::parse("#ffff00"));
    EXPECT_EQ(target->style->fill.getColor().toRGBA(), sample.toRGBA());
    if (DocumentUndo::undo(one.get())) {
        one->ensureUpToDate();
        EXPECT_EQ(target->style->fill.getColor().toRGBA(), original);
    } else {
        ADD_FAILURE() << "Sampling a new color must record one edit";
    }
    EXPECT_FALSE(DocumentUndo::undo(one.get()));

    // The sample from A arrives after the same editor has opened for B.
    ASSERT_NO_FATAL_FAILURE(arm());
    paint.set_desktop(nullptr);
    paint.set_document(two.get());
    paint.update_from_object(other);
    menu->popup();
    pump();
    auto const before = sp_repr_save_buf(two->getReprDoc());
    deliver();
    EXPECT_EQ(sp_repr_save_buf(two->getReprDoc()), before);
    EXPECT_EQ(target->style->fill.getColor().toRGBA(), original);
    EXPECT_FALSE(DocumentUndo::undo(one.get()));
    EXPECT_FALSE(DocumentUndo::undo(two.get()));
    menu->popdown();
    pump();
}

TEST_F(StrokeStyleTest, PaintPopoverStaysWithTheOpeningDocument)
{
    if (!std::getenv("PROOF_SHOW_WINDOWS")) GTEST_SKIP() << "Paint popup requires a private desktop";
    auto prefs = Preferences::get()->temporaryPreferences();
    auto host = SPDocument::createNewDoc(nullptr, true);
    SPDesktop desktop(host->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });

    // Two independent documents reuse the same SVG ids.
    auto drawing = [](char const *color) {
        auto svg = gradient_art(color);
        svg.replace(svg.find("#808080"), 7, color);
        auto doc = SPDocument::createNewDocFromMem(svg);
        doc->ensureUpToDate();
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::clearUndo(doc.get());
        DocumentUndo::clearRedo(doc.get());
        doc->setModifiedSinceSave(false);
        return doc;
    };
    auto one = drawing("#ff0000");
    auto two = drawing("#0000ff");
    auto red = cast<SPGradient>(one->getObjectById("solid"));
    auto blue = cast<SPGradient>(two->getObjectById("solid"));
    ASSERT_TRUE(red && blue);
    InkPropertyGrid grid_a, grid_b;
    PaintAttribute a(PaintAttribute::AllParts, 0), b(PaintAttribute::AllParts, 0);
    a.insert_widgets(grid_a);
    b.insert_widgets(grid_b);
    a.set_document(one.get());
    a.update_from_object(one->getObjectById("swatch"));
    Gtk::Box panels(Gtk::Orientation::HORIZONTAL);
    panels.append(grid_a);
    panels.append(grid_b);
    Gtk::Window window;
    window.set_child(panels);
    window.present();
    pump();
    auto close = scope_exit([&] {
        window.hide();
        window.unset_child();
        a.update_from_object(nullptr);
        b.update_from_object(nullptr);
        a.set_document(nullptr);
        b.set_document(nullptr);
        pump();
    });
    auto button = [](Gtk::Widget &grid, bool fill) -> Gtk::MenuButton * {
        for (auto menu : collect<Gtk::MenuButton>(grid)) {
            if (menu->get_tooltip_text() == (fill ? _("Fill paint") : _("Stroke paint"))) return menu;
        }
        return nullptr;
    };
    auto const before_a = sp_repr_save_buf(one->getReprDoc());
    auto const before_b = sp_repr_save_buf(two->getReprDoc());
    for (bool fill : {true, false}) {
        SCOPED_TRACE(fill ? "fill" : "stroke");
        auto first = button(grid_a, fill);
        ASSERT_TRUE(first);
        auto shared = PaintPopoverManager::get().get_switch(fill);
        auto editors = collect<SwatchEditor>(*shared);
        ASSERT_EQ(editors.size(), 1u);
        auto picker = editors.front();
        first->popup();
        pump();
        ASSERT_TRUE(first->get_popover() && first->get_popover()->get_visible());
        EXPECT_EQ(picker->get_selected_vector(), red);

        // A background panel can be initialized while the picker is open.
        b.set_document(two.get());
        b.update_from_object(two->getObjectById("swatch"));
        pump();
        EXPECT_EQ(picker->get_selected_vector(), red);
        shared->get_swatch_changed().emit(blue, UI::EditOperation::Rename, nullptr, {}, "Wrong document");
        EXPECT_FALSE(blue->getAttribute("inkscape:label"));
        EXPECT_EQ(sp_repr_save_buf(two->getReprDoc()), before_b);
        first->popdown();
        pump();
        auto second = button(grid_b, fill);
        ASSERT_TRUE(second);
        second->popup();
        pump();
        EXPECT_EQ(picker->get_selected_vector(), blue);
        second->popdown();
        pump();
        first->popup();
        pump();
        EXPECT_EQ(picker->get_selected_vector(), red);
        first->popdown();
        pump();
    }
    // A gradient editor can receive a late offset independently of
    // the menu's signals. The second drawing now shows a flat colour.
    auto shared = PaintPopoverManager::get().get_switch(true);
    auto gradients = collect<GradientEditor>(*shared);
    ASSERT_EQ(gradients.size(), 1u);
    auto strips = collect<GradientWithStops>(*gradients.front());
    ASSERT_EQ(strips.size(), 1u);
    a.update_from_object(one->getObjectById("source"));
    auto first = button(grid_a, true);
    auto second = button(grid_b, true);
    first->popup();
    pump();
    ASSERT_EQ(gradients.front()->getVector(), one->getObjectById("ramp"));
    first->popdown();
    pump();
    b.update_from_object(two->getObjectById("target"));
    second->popup();
    pump();
    EXPECT_EQ(gradients.front()->getVector(), nullptr);
    strips.front()->signal_stop_offset_changed().emit(1, .75);
    second->popdown();
    pump();
    EXPECT_EQ(sp_repr_save_buf(two->getReprDoc()), before_b);
    EXPECT_EQ(sp_repr_save_buf(one->getReprDoc()), before_a);
    EXPECT_FALSE(DocumentUndo::undo(one.get()));
    EXPECT_FALSE(DocumentUndo::undo(two.get()));

    // The correct swatch remains editable, with exactly one Undo in A.
    a.update_from_object(one->getObjectById("swatch"));
    first->popup();
    pump();
    shared->get_swatch_changed().emit(red, UI::EditOperation::Rename, nullptr, {}, "Red locally");
    first->popdown();
    pump();
    EXPECT_STREQ(red->getAttribute("inkscape:label"), "Red locally");
    EXPECT_EQ(sp_repr_save_buf(two->getReprDoc()), before_b);
    ASSERT_TRUE(DocumentUndo::undo(one.get()));
    EXPECT_FALSE(one->getObjectById("solid")->getAttribute("inkscape:label"));
    EXPECT_FALSE(DocumentUndo::undo(one.get()));
    EXPECT_FALSE(DocumentUndo::undo(two.get()));
}

TEST_F(StrokeStyleTest, PaintControlsRestoreLastSolidColorOfEachTarget)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='100'><defs><linearGradient id='ramp'>"
        "<stop offset='0' stop-color='#ff0000'/><stop offset='1' stop-color='#0000ff'/></linearGradient></defs>"
        "<rect id='source' width='20' height='10' style='fill:device-cmyk(0.1234 0.2345 0.3456 0.0567);"
        "stroke:device-cmyk(0.8765 0.0432 0.6543 0.1098);stroke-width:2'/>"
        "<rect id='bare' y='20' width='20' height='10' style='fill:none;stroke:none'/>"
        "<rect id='different' y='40' width='20' height='10' style='fill:#00ff00;stroke:#ff00ff'/>"
        "<rect id='target' x='50' y='50' width='40' height='30' style='fill:none;fill-opacity:0.6;"
        "stroke:url(#ramp);stroke-opacity:0.4;stroke-width:3.25;opacity:0.7'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto selection = desktop.getSelection();
    auto source = doc->getObjectById("source");
    auto target = doc->getObjectById("target");
    ASSERT_TRUE(source && target);

    // Both colors are seen once, then None replaces them and a mixed selection follows.
    selection->set(source);
    pump();
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    controls.execute(Command::None);
    controls.execute(Command::ToggleTarget);
    controls.execute(Command::None);
    doc->ensureUpToDate();
    ASSERT_TRUE(source->style->fill.isNone() && source->style->stroke.isNone());
    selection->set(doc->getObjectById("bare"));
    selection->add(doc->getObjectById("different"));
    selection->set(target);
    pump();

    auto const cleared = sp_repr_save_buf(doc->getReprDoc());
    auto const check = [&](bool fill, std::vector<double> const &expected) {
        SCOPED_TRACE(fill ? "fill" : "stroke");
        auto const kept = apart_from(*target, fill);
        controls.execute(Command::Color);
        doc->ensureUpToDate();
        auto const &paint = *target->style->getFillOrStroke(fill);
        ASSERT_TRUE(paint.isColor());
        ASSERT_EQ(paint.getColor().size(), expected.size());
        for (unsigned i = 0; i < expected.size(); ++i) EXPECT_NEAR(paint.getColor()[i], expected[i], 1e-6);
        EXPECT_EQ(apart_from(*target, fill), kept);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), cleared);
    };
    check(false, {0.8765, 0.0432, 0.6543, 0.1098});
    controls.execute(Command::ToggleTarget);
    check(true, {0.1234, 0.2345, 0.3456, 0.0567});

    // Only the two None steps are left.
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(StrokeStyleTest, PaintControlsFitLastGradientOfEachTargetToNewShape)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto selection = desktop.getSelection();
    auto source = doc->getObjectById("source");
    auto target = cast<SPItem>(doc->getObjectById("target"));
    ASSERT_TRUE(source && target);
    auto const ramp = gradient_stops(*source, true), glow = gradient_stops(*source, false);
    ASSERT_EQ(ramp.size(), 3u);
    ASSERT_EQ(glow.size(), 2u);
    auto const geometry = [&](char const *id) { return cast<SPGradient>(doc->getObjectById(id))->getGradientGeom(); };
    auto const placed = geometry("placed"), around = geometry("around");

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    selection->set(source);
    selection->set(doc->getObjectById("swatch")); // A gradient element, but a solid paint.
    selection->add(doc->getObjectById("bare"));
    selection->set(doc->getObjectById("bare"));
    selection->set(target);
    pump();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before); // Remembering edits nothing.

    auto const check = [&](bool fill, std::vector<std::pair<double, uint32_t>> const &expected) {
        SCOPED_TRACE(fill ? "fill" : "stroke");
        auto const kept = apart_from(*target, fill);
        controls.execute(Command::Gradient);
        doc->ensureUpToDate();
        ASSERT_EQ(gradient_stops(*target, fill), expected);
        EXPECT_EQ(apart_from(*target, fill), kept);
        EXPECT_EQ(geometry("placed"), placed); // The first shape keeps its own placement.
        EXPECT_EQ(geometry("around"), around);

        // Compare in the shape's coordinates, whichever gradientUnits the new gradient has.
        auto const box = target->geometricBounds(), painted = target->visualBounds();
        ASSERT_TRUE(box && painted);
        auto server = target->style->getFillOrStroke(fill)->href->getObject();
        if (fill) {
            auto linear = cast<SPLinearGradient>(server);
            ASSERT_TRUE(linear);
            auto const place = linear->get_gs2d_matrix(Geom::identity(), *box);
            auto const from = Geom::Point(linear->x1.computed, linear->y1.computed) * place;
            auto const to = Geom::Point(linear->x2.computed, linear->y2.computed) * place;
            auto reach = *painted;
            reach.expandBy(0.01);
            EXPECT_TRUE(reach.contains(from) && reach.contains(to));
            EXPECT_NEAR(Geom::distance((from + to) / 2, box->midpoint()), 0, 1e-3);
            EXPECT_GE(Geom::distance(from, to), box->width() / 2);
        } else {
            auto radial = cast<SPRadialGradient>(server);
            ASSERT_TRUE(radial);
            auto const place = radial->get_gs2d_matrix(Geom::identity(), *box);
            auto const center = Geom::Point(radial->cx.computed, radial->cy.computed) * place;
            EXPECT_NEAR(Geom::distance(center, box->midpoint()), 0, 1e-3);
            EXPECT_GT(radial->r.computed, 0);
        }

        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before); // New definitions go too.
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    };
    check(true, ramp);
    controls.execute(Command::ToggleTarget);
    check(false, glow);
}

TEST_F(StrokeStyleTest, PaintControlsRestoreTheSwatchButNeverReuseADeletedId)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    sp_repr_css_set_property(desktop.current, "fill", "#00ff44");
    auto *bare = doc->getObjectById("bare");
    auto *swatch = doc->getObjectById("solid");
    ASSERT_TRUE(bare && swatch);
    auto *selection = desktop.getSelection();
    selection->set(doc->getObjectById("swatch"));
    selection->clear(); // Showing defaults mustn't substitute an unrelated solid.
    auto *css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "stroke", "#ff0088");
    sp_desktop_set_style(&desktop, css);
    sp_repr_css_attr_unref(css);
    selection->set(bare);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    controls.execute(Command::Color);
    doc->ensureUpToDate();
    ASSERT_TRUE(bare->style->fill.isPaintserver());
    EXPECT_EQ(bare->style->fill.href->getObject(), swatch);
    EXPECT_TRUE(bare->style->stroke.isNone());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    pump();
    ASSERT_TRUE(bare->style->fill.isNone());
    auto *old = swatch->getRepr();
    auto *replacement = old->duplicate(doc->getReprDoc());
    auto *parent = old->parent();
    parent->removeChild(old);
    parent->appendChild(replacement);
    GC::release(replacement);
    doc->ensureUpToDate();
    ASSERT_TRUE(doc->getObjectById("solid"));
    ASSERT_EQ(doc->getObjectById("solid")->getRepr(), replacement);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    controls.execute(Command::Color);
    doc->ensureUpToDate();
    EXPECT_TRUE(bare->style->fill.isNone());
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(StrokeStyleTest, PaintControlsRecoverACollectedGradientWithItsInk)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
           xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
           xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" width="120" height="120">
        <defs><linearGradient id="ramp" inkscape:collect="always" spreadMethod="reflect">
          <stop offset="0" style="stop-color:device-cmyk(0.35 0 0 0);stop-opacity:0.625"
                proof:ink="Sky" proof:ink-alternate="device-cmyk(1 0 0 0)" proof:ink-tint="0.35"
                proof:gradient-midpoint="0.25"/>
          <stop offset="0.5" stop-color="red"/><stop offset="0.5" stop-color="blue"/>
          <stop offset="1" stop-color="white"/>
        </linearGradient></defs>
        <rect id="a" width="20" height="20" style="fill:url(#ramp);fill-opacity:0.42;stroke:#123456"/>
        <g id="group" style="fill:none"><rect width="5" height="5" sodipodi:insensitive="1"/></g>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto *item = doc->getObjectById("a");
    ASSERT_TRUE(item);
    desktop.getSelection()->set(item);
    auto const before = gradient_stops(*item, true);
    ASSERT_EQ(before.size(), 4u);
    auto const kept = apart_from(*item, true);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    controls.execute(Command::None);
    pump();
    ASSERT_FALSE(doc->getObjectById("ramp"));
    auto const cleared = sp_repr_save_buf(doc->getReprDoc());
    desktop.getSelection()->set(doc->getObjectById("group"));
    controls.execute(Command::Gradient);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), cleared);
    desktop.getSelection()->set(item);
    controls.execute(Command::Gradient);
    doc->ensureUpToDate();
    EXPECT_EQ(gradient_stops(*item, true), before);
    EXPECT_EQ(apart_from(*item, true), kept);
    ASSERT_TRUE(item->style->fill.isPaintserver());
    auto *gradient = cast<SPGradient>(item->style->fill.href->getObject());
    ASSERT_TRUE(gradient);
    EXPECT_EQ(gradient->fetchSpread(), SP_GRADIENT_SPREAD_REFLECT);
    auto *stop = gradient->getVector()->getFirstStop();
    ASSERT_TRUE(stop);
    EXPECT_STREQ(stop->getRepr()->attribute("proof:gradient-midpoint"), "0.25");
    auto const ink = SpotInk::read(stop->getRepr());
    ASSERT_TRUE(ink);
    EXPECT_EQ(ink->name, "Sky");
    EXPECT_DOUBLE_EQ(ink->tint, 0.35);
    EXPECT_NEAR(stop->getColor().getOpacity(), 0.625, 1e-7);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), cleared);
}

TEST_F(StrokeStyleTest, PaintControlsRestoreHorizontalAndVerticalGradientStrokesTogether)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" width="160" height="100">
        <defs><radialGradient id="r" gradientUnits="userSpaceOnUse" cx="25" cy="25" r="30">
          <stop offset="0" stop-color="red"/><stop offset="1" stop-color="blue"/>
        </radialGradient></defs>
        <path id="h" d="M10 25H80" style="stroke:url(#r);stroke-width:4;fill:none"/>
        <path id="v" d="M120 25V85" style="stroke:url(#r);stroke-width:6;fill:none"/>
        <rect id="rect" x="10" y="50" width="70" height="30" style="fill:#ffeedd;stroke:url(#r);stroke-width:3"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto *selection = desktop.getSelection();
    for (auto const *id : {"h", "v", "rect"}) selection->add(doc->getObjectById(id));
    doc->ensureUpToDate();
    auto const stops = gradient_stops(*doc->getObjectById("h"), false);
    ASSERT_EQ(stops.size(), 2u);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    controls.execute(Command::ToggleTarget);
    controls.execute(Command::None);
    doc->ensureUpToDate();
    pump();
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    controls.execute(Command::Gradient);
    doc->ensureUpToDate();
    for (auto *item : selection->items_vector()) {
        SCOPED_TRACE(item->getId());
        ASSERT_EQ(gradient_stops(*item, false), stops);
        auto *placed = cast<SPRadialGradient>(item->style->stroke.href->getObject());
        ASSERT_TRUE(placed);
        auto const box = item->visualBounds();
        ASSERT_TRUE(box);
        EXPECT_NEAR(placed->r.computed, box->width() / 2, 1e-5);
        EXPECT_NEAR(placed->r.computed * placed->gradientTransform[3], box->height() / 2, 1e-4);
        EXPECT_TRUE(std::isfinite(placed->gradientTransform.det()));
    }
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(StrokeStyleTest, PaintControlsDoNotRepaintAWholeStoryThroughSelectedLetters)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/autoscrolldistance/value", -1000);
    auto svg = gradient_art("#ff0000");
    svg.insert(svg.find("</svg>"), "<text id='type' x='1' y='25' style='fill:none;stroke:none'>ABCD</text>");
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto *type = cast<SPItem>(doc->getObjectById("type"));
    ASSERT_TRUE(type);
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    desktop.getSelection()->set(doc->getObjectById("source"));
    desktop.getSelection()->set(doc->getObjectById("swatch"));
    desktop.getSelection()->set(type);
    desktop.setTool("/tools/text");
    auto reset = scope_exit([&] { desktop.setTool(""); });
    auto *tool = dynamic_cast<UI::Tools::TextTool *>(desktop.getTool());
    ASSERT_TRUE(tool && tool->textItem() == type);
    auto const *layout = te_get_layout(type);
    ASSERT_TRUE(layout);
    tool->text_sel_start = layout->charIndexToIterator(1);
    tool->text_sel_end = layout->charIndexToIterator(3);
    desktop.emit_text_cursor_moved(tool);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    controls.execute(Command::Color);
    controls.execute(Command::Gradient);
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_TRUE(type->style->fill.isNone());
}

// Finish a shape the same way as the four drag tools, including the
// selection changes and the single Undo boundary.
SPItem *finish_painted_rect(SPDesktop &desktop, char const *id, char const *x, char const *width)
{
    auto doc = desktop.getDocument();
    auto node = doc->getReprDoc()->createElement("svg:rect");
    node->setAttribute("id", id);
    node->setAttribute("x", x);
    node->setAttribute("width", width);
    node->setAttribute("height", "24");
    node->setAttribute("style", "fill:#34aabc;stroke:none;stroke-width:4");
    doc->getReprRoot()->appendChild(node);
    GC::release(node);
    auto item = cast<SPItem>(doc->getObjectById(id));
    doc->ensureUpToDate();
    apply_creation_paints(&desktop, item, "/tools/shapes/rect");
    desktop.getSelection()->set(item);
    DocumentUndo::done(doc, RC_("Undo", "Create rectangle"), "");
    desktop.getSelection()->clear();
    doc->ensureUpToDate();
    return item;
}

constexpr std::string_view drawing_mesh_svg = R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">
      <defs>
        <meshgradient id="grid" color="#00aaff" gradientUnits="userSpaceOnUse">
          <meshrow><meshpatch>
            <stop id="point" path="l 40,0" style="stop-color:currentColor;stop-opacity:0.375"/>
            <stop path="l 0,30" style="stop-color:#ffffff"/>
            <stop path="l -40,0" style="stop-color:#aabbcc"/>
            <stop path="l 0,-30" style="stop-color:#808080"/>
          </meshpatch></meshrow>
        </meshgradient>
        <meshgradient id="view" xlink:href="#grid" gradientUnits="userSpaceOnUse"/>
      </defs>
      <rect id="source" width="40" height="30" fill="url(#view)"/>
    </svg>)svg";

TEST_F(StrokeStyleTest, PaintControlsFitIndependentMeshesFromOneDefault)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    auto doc = SPDocument::createNewDocFromMem(drawing_mesh_svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto chooser = PaintSwitch::create(true, true, true);
    chooser->set_desktop(&desktop);
    chooser->set_document(doc.get());
    int refreshed = 0;
    auto connections = connect_selection_paint(*chooser, true, [&] { return &desktop; },
                                                [] { return false; }, 0, [&] { ++refreshed; });
    auto source = cast<SPMeshGradient>(doc->getObjectById("view"));
    ASSERT_TRUE(source);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    chooser->get_mesh_changed().emit(source);
    EXPECT_EQ(refreshed, 1);
    for (auto &connection : connections) connection.disconnect();
    chooser->set_desktop(nullptr);
    chooser->set_document(nullptr);
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    ASSERT_TRUE(finish_painted_rect(desktop, "narrow", "48", "12"));
    auto const once = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_TRUE(finish_painted_rect(desktop, "wide", "70", "78"));
    auto check = [](SPDocument &doc) {
        doc.ensureUpToDate();
        auto previous = cast<SPStop>(doc.getObjectById("point"));
        ASSERT_TRUE(previous);
        for (auto id : {"narrow", "wide"}) {
            auto shape = cast<SPItem>(doc.getObjectById(id));
            ASSERT_TRUE(shape);
            auto applied = cast<SPMeshGradient>(shape->style->getFillPaintServer());
            ASSERT_TRUE(applied);
            EXPECT_FALSE(shape->style->getStrokePaintServer());
            EXPECT_EQ(applied->getArray(), applied);
            applied->ensureArray();
            ASSERT_FALSE(applied->array.corners.empty());
            auto copied = applied->array.corners.front()->stop;
            ASSERT_TRUE(copied);
            EXPECT_NE(copied, previous);
            EXPECT_EQ(copied->getColor().toRGBA() >> 8, 0x00aaffu);
            EXPECT_NEAR(copied->getColor().getOpacity(), .375, 1e-5);
            auto bounds = (applied->array.outline_path() * applied->gradientTransform).boundsExact();
            auto box = shape->geometricBounds();
            ASSERT_TRUE(bounds && box);
            EXPECT_NEAR(bounds->left(), box->left(), 1e-4);
            EXPECT_NEAR(bounds->width(), box->width(), 1e-4);
            EXPECT_NEAR(bounds->height(), box->height(), 1e-4);
            previous = copied;
        }
    };
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), once);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    auto foreign = cast<SPMeshGradient>(reopened->getObjectById("grid"));
    ASSERT_TRUE(foreign);
    EXPECT_FALSE(set_creation_mesh(&desktop, true, foreign));
    // A new resource with the same id cannot take the old mesh's place.
    auto repr = source->getRepr();
    auto replacement = repr->duplicate(doc->getReprDoc());
    auto parent = repr->parent();
    parent->removeChild(repr);
    parent->appendChild(replacement);
    GC::release(replacement);
    auto plain = finish_painted_rect(desktop, "plain", "90", "26");
    ASSERT_TRUE(plain);
    EXPECT_FALSE(plain->style->getFillPaintServer());
}

TEST_F(StrokeStyleTest, PaintControlsStartANewMeshOnEachOutline)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    prefs->setInt("/tools/mesh/mesh_geometry", SP_MESH_GEOMETRY_NORMAL);
    prefs->setInt("/tools/mesh/mesh_rows", 1);
    prefs->setInt("/tools/mesh/mesh_cols", 1);
    auto doc = SPDocument::createNewDocFromMem(drawing_mesh_svg);
    auto next = SPDocument::createNewDocFromMem(drawing_mesh_svg);
    ASSERT_TRUE(doc && next);
    doc->ensureUpToDate();
    next->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_TRUE(set_creation_mesh(&desktop, false, nullptr));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    SPMeshGradient *previous = nullptr;
    for (auto id : {"a", "b", "named"}) {
        if (std::string_view(id) == "named") {
            auto source = cast<SPMeshGradient>(doc->getObjectById("view"));
            ASSERT_TRUE(source);
            ASSERT_TRUE(set_creation_mesh(&desktop, false, source));
        }
        auto item = finish_painted_rect(desktop, id, "2", "40");
        ASSERT_TRUE(item);
        EXPECT_EQ(item->style->fill.getColor().toRGBA(), 0x34aabcffu);
        auto stroke = cast<SPMeshGradient>(item->style->getStrokePaintServer());
        ASSERT_TRUE(stroke);
        EXPECT_NE(stroke, previous);
        previous = stroke;
        stroke->ensureArray();
        auto bounds = (stroke->array.outline_path() * stroke->gradientTransform).boundsExact();
        auto box = item->visualBounds();
        ASSERT_TRUE(bounds && box);
        EXPECT_NEAR(bounds->left(), box->left(), 1e-4);
        EXPECT_NEAR(bounds->width(), box->width(), 1e-4);
        EXPECT_NEAR(bounds->height(), box->height(), 1e-4);
    }
    ASSERT_TRUE(set_creation_mesh(&desktop, true, cast<SPMeshGradient>(doc->getObjectById("view"))));
    desktop.setDocument(next.get());
    pump();
    doc.reset();
    auto plain = finish_painted_rect(desktop, "plain", "4", "52");
    ASSERT_TRUE(plain);
    EXPECT_FALSE(plain->style->getFillPaintServer());
    EXPECT_FALSE(plain->style->getStrokePaintServer());
}

constexpr std::string_view drawing_pattern_svg = R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
         xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">
      <defs>
        <linearGradient id="ramp"><stop style="stop-color:#abcdef"/><stop offset="1"/></linearGradient>
        <clipPath id="cut"><rect id="old-cut" width="2" height="3"/></clipPath>
        <pattern id="tile" inkscape:label="Bricks" width="20" height="10" patternUnits="userSpaceOnUse"
                 style="fill:#ff0000"><rect id="brick" width="15" height="6"/></pattern>
        <pattern id="placement" xlink:href="#tile" patternTransform="translate(5,4)"/>
      </defs>
      <rect id="existing" width="40" height="30" fill="url(#placement)"/>
    </svg>)svg";

PatternSettings tile_settings()
{
    return {{}, "Bricks", Geom::Scale(2, 3), Geom::Point(4, 5), false, Geom::Scale(20, 10)};
}

TEST_F(StrokeStyleTest, PaintControlsShareTilesAndKeepEachPlacementIndependent)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    auto doc = SPDocument::createNewDocFromMem(drawing_pattern_svg);
    auto next = SPDocument::createNewDocFromMem(drawing_pattern_svg);
    ASSERT_TRUE(doc && next);
    doc->ensureUpToDate();
    next->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto source = cast<SPPattern>(doc->getObjectById("placement"));
    auto root = cast<SPPattern>(doc->getObjectById("tile"));
    ASSERT_TRUE(source && root);
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    PatternChoice choice{source, nullptr, tile_settings()};
    ASSERT_TRUE(set_creation_pattern(&desktop, true, choice));
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    root->getRepr()->setAttribute("inkscape:label", "A later name");
    DocumentUndo::done(doc.get(), RC_("Undo", "Rename tile"), "");
    auto const renamed = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_TRUE(finish_painted_rect(desktop, "one", "40", "28"));
    auto const once = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_TRUE(finish_painted_rect(desktop, "two", "80", "64"));

    auto check = [](SPDocument &d) {
        d.ensureUpToDate();
        auto original = cast<SPPattern>(d.getObjectById("placement"));
        auto root = cast<SPPattern>(d.getObjectById("tile"));
        ASSERT_TRUE(original && root);
        EXPECT_EQ(original->getTransform().translation(), Geom::Point(5, 4));
        EXPECT_EQ(root->style->fill.getColor().toRGBA(), 0xff0000ffu);
        auto prev = original;
        for (auto id : {"one", "two"}) {
            auto shape = cast<SPItem>(d.getObjectById(id));
            ASSERT_TRUE(shape);
            auto link = cast<SPPattern>(shape->style->getFillPaintServer());
            ASSERT_TRUE(link);
            EXPECT_NE(link, prev);
            EXPECT_NE(link, original);
            EXPECT_EQ(link->rootPattern(), root);
            EXPECT_DOUBLE_EQ(link->getTransform()[0], 2);
            EXPECT_DOUBLE_EQ(link->getTransform()[3], 3);
            EXPECT_DOUBLE_EQ(link->x(), 4);
            EXPECT_DOUBLE_EQ(link->y(), 5);
            EXPECT_NEAR(link->width(), 24, 1e-5);
            EXPECT_NEAR(link->height(), 11, 1e-5);
            EXPECT_FALSE(shape->style->getStrokePaintServer());
            prev = link;
        }
    };
    check(*doc);
    auto parsed = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(parsed);
    check(*parsed);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), once);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), renamed);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);

    // A colour and a name change apply only to the new tile. The document
    // pattern used on existing objects must stay completely untouched.
    choice.settings.color.emplace(0x4080ccffu);
    choice.settings.label = "Blue bricks";
    auto const unchanged = sp_repr_save_buf(doc->getReprDoc());
    auto request = CreationPattern::capture(doc.get(), choice);
    ASSERT_TRUE(request);
    auto sample = request->preview(root, 32, 1);
    ASSERT_TRUE(sample);
    sample->flush();
    int blue_pixels = 0;
    for (int y = 0; y < sample->get_height(); ++y) {
        auto row = reinterpret_cast<uint32_t const *>(sample->get_data() + y * sample->get_stride());
        for (int x = 0; x < sample->get_width(); ++x) {
            auto rgb = row[x];
            if ((rgb & 255) > ((rgb >> 16) & 255) + 48) ++blue_pixels;
        }
    }
    EXPECT_GT(blue_pixels, 10);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), unchanged);
    ASSERT_TRUE(set_creation_pattern(&desktop, false, choice));
    auto item = finish_painted_rect(desktop, "both", "2", "60");
    ASSERT_TRUE(item);
    auto fill = cast<SPPattern>(item->style->getFillPaintServer());
    auto outline = cast<SPPattern>(item->style->getStrokePaintServer());
    ASSERT_TRUE(fill && outline);
    EXPECT_EQ(fill->rootPattern(), root);
    auto blue = outline->rootPattern();
    ASSERT_TRUE(blue && blue != root);
    EXPECT_EQ(blue->style->fill.getColor().toRGBA(), 0x4080ccffu);
    EXPECT_STREQ(blue->getAttribute("inkscape:label"), "Blue bricks");
    EXPECT_EQ(root->style->fill.getColor().toRGBA(), 0xff0000ffu);
    EXPECT_STREQ(root->getAttribute("inkscape:label"), "Bricks");
    EXPECT_EQ(doc->getObjectById("brick")->parent, root);
    choice.pattern = cast<SPPattern>(next->getObjectById("placement"));
    EXPECT_FALSE(set_creation_pattern(&desktop, true, choice));
    choice.pattern = root;
    choice.settings.transform = Geom::Scale(0, 1);
    EXPECT_FALSE(set_creation_pattern(&desktop, true, choice));
    desktop.setDocument(next.get());
    pump();
    doc.reset();
    auto plain = finish_painted_rect(desktop, "plain", "4", "52");
    ASSERT_TRUE(plain);
    EXPECT_FALSE(plain->style->getFillPaintServer());
    EXPECT_FALSE(plain->style->getStrokePaintServer());
}

TEST_F(StrokeStyleTest, PaintControlsDeferStockPatternsAndResolveConflictingIds)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    auto doc = SPDocument::createNewDocFromMem(drawing_pattern_svg);
    auto stock = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">
        <defs>
          <linearGradient id="colours"><stop style="stop-color:#3311aa"/><stop offset="1"/></linearGradient>
          <linearGradient id="ramp" xlink:href="#colours"/>
          <clipPath id="cut"><rect width="6" height="7"/></clipPath>
          <pattern id="tile" width="8" height="8" patternUnits="userSpaceOnUse">
            <rect id="brick" width="8" height="8" style="fill:url(#ramp)" clip-path="url(#cut)"/>
          </pattern>
        </defs>
      </svg>)svg"));
    ASSERT_TRUE(doc && stock);
    doc->ensureUpToDate();
    stock->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto source = cast<SPPattern>(stock->getObjectById("tile"));
    ASSERT_TRUE(source);
    auto const library = sp_repr_save_buf(stock->getReprDoc());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    ASSERT_TRUE(set_creation_pattern(&desktop, true, {source, stock.get(), tile_settings()}));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    ASSERT_TRUE(finish_painted_rect(desktop, "first", "30", "50"));
    ASSERT_TRUE(finish_painted_rect(desktop, "second", "94", "30"));
    auto check = [](SPDocument &d) {
        d.ensureUpToDate();
        auto original = d.getObjectById("tile");
        ASSERT_TRUE(original);
        EXPECT_EQ(d.getObjectById("brick")->parent, original);
        auto old = cast<SPGradient>(d.getObjectById("ramp"));
        ASSERT_TRUE(old && old->getFirstStop());
        EXPECT_EQ(old->getFirstStop()->getColor().toRGBA(), 0xabcdefffu);
        SPPattern *shared = nullptr;
        for (auto id : {"first", "second"}) {
            auto shape = cast<SPItem>(d.getObjectById(id));
            ASSERT_TRUE(shape);
            auto link = cast<SPPattern>(shape->style->getFillPaintServer());
            ASSERT_TRUE(link);
            auto root = link->rootPattern();
            ASSERT_TRUE(root && root != link);
            EXPECT_NE(root, original);
            if (shared) EXPECT_EQ(root, shared);
            shared = root;
            auto brick = cast<SPItem>(root->firstChild());
            ASSERT_TRUE(brick && brick->getClipObject());
            auto clip = brick->getClipObject();
            EXPECT_NE(clip, d.getObjectById("cut"));
            ASSERT_TRUE(clip->firstChild());
            EXPECT_STREQ(clip->firstChild()->getAttribute("width"), "6");
            auto copied = cast<SPGradient>(brick->style->getFillPaintServer());
            ASSERT_TRUE(copied && copied->getVector() && copied->getVector()->getFirstStop());
            EXPECT_NE(copied, old);
            EXPECT_EQ(copied->getVector()->getFirstStop()->getColor().toRGBA(), 0x3311aaffu);
        }
    };
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
    EXPECT_EQ(sp_repr_save_buf(stock->getReprDoc()), library);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    ASSERT_TRUE(finish_painted_rect(desktop, "first", "20", "36"));
    ASSERT_TRUE(finish_painted_rect(desktop, "second", "70", "32"));
    check(*doc);
    EXPECT_EQ(sp_repr_save_buf(stock->getReprDoc()), library);
}

TEST_F(StrokeStyleTest, PaintControlsCopyEmbeddedStockTileWithoutExternalLinks)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    auto doc = SPDocument::createNewDocFromMem(drawing_pattern_svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    for (auto library : sp_get_stock_patterns()) {
        for (auto server : sp_get_pattern_list(library)) {
            auto source = cast<SPPattern>(server);
            if (!source) continue;
            auto images = sp_repr_lookup_name_many(source->getRepr(), "svg:image");
            if (images.size() != 1) continue;
            auto href = [](XML::Node const &node) {
                auto value = node.attribute("href");
                if (!value) value = node.attribute("xlink:href");
                return std::string_view(value ? value : "");
            };
            auto original = href(*images.front());
            if (!original.starts_with("data:image/")) continue;
            auto settings = tile_settings();
            settings.label = sp_get_pattern_label(source);
            ASSERT_TRUE(set_creation_pattern(&desktop, true, {source, library, settings}));
            ASSERT_TRUE(finish_painted_rect(desktop, "bitmap", "5", "72"));
            auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
            ASSERT_TRUE(reopened);
            reopened->ensureUpToDate();
            auto item = cast<SPItem>(reopened->getObjectById("bitmap"));
            ASSERT_TRUE(item);
            auto link = cast<SPPattern>(item->style->getFillPaintServer());
            ASSERT_TRUE(link && link->rootPattern());
            auto root = link->rootPattern();
            auto copies = sp_repr_lookup_name_many(root->getRepr(), "svg:image");
            ASSERT_EQ(copies.size(), 1u);
            EXPECT_TRUE(href(*copies.front()) == original);
            EXPECT_EQ(sp_get_pattern_label(root), settings.label.raw());
            return;
        }
    }
    FAIL() << "Expected a bundled pattern with one embedded image";
}

TEST_F(StrokeStyleTest, StockPatternPreviewsYieldWithoutChangingSelection)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/test-pattern-tiles/currentSet", 0);
    prefs->setInt("/test-pattern-tiles/tileSize", 55);
    auto doc = SPDocument::createNewDocFromMem(std::string_view("<svg xmlns='http://www.w3.org/2000/svg'/>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto editor = std::make_unique<PatternEditor>("/test-pattern-tiles", PatternManager::get());
    int changed = 0;
    editor->signal_changed().connect([&] { ++changed; });
    auto const begin = g_get_monotonic_time();
    gint64 longest_file = 0;
    int files = 0;
    for (;;) {
        auto const here = g_get_monotonic_time();
        if (!StockPaintDocuments::get().preload_one()) break;
        longest_file = std::max(longest_file, g_get_monotonic_time() - here);
        ++files;
    }
    auto const start = g_get_monotonic_time();
    editor->set_document(doc.get());
    auto const attached = g_get_monotonic_time();
    auto const selected = editor->get_selected_stock_pattern();
    ASSERT_FALSE(selected.first.empty());
    ASSERT_TRUE(selected.second);
    auto const prepared = g_get_monotonic_time();
    auto ready = [&] {
        int tiles = 0, images = 0;
        for (auto gallery : collect<Gtk::FlowBox>(*editor)) {
            for (auto image : collect<Gtk::Image>(*gallery)) {
                ++tiles;
                images += gtk_image_get_storage_type(image->gobj()) == GTK_IMAGE_PAINTABLE;
            }
        }
        return std::pair{tiles, images};
    };
    auto const [total, initial] = ready();
    ASSERT_GT(total, 10);
    EXPECT_LT(initial, total);
    auto const context = Glib::MainContext::get_default();
    int iterations = 0;
    gint64 slowest = 0;
    while (context->pending() && iterations++ < 1000) {
        auto const here = g_get_monotonic_time();
        context->iteration(false);
        slowest = std::max(slowest, g_get_monotonic_time() - here);
        if (iterations == 1) EXPECT_LT(ready().second, total);
    }
    auto const elapsed = g_get_monotonic_time() - prepared;
    std::cout << "Stock gallery: " << files << " files in " << (start - begin) / 1000.
              << " ms, longest file " << longest_file / 1000. << " ms, attach "
              << (attached - start) / 1000. << " ms, selection "
              << (prepared - attached) / 1000. << " ms, ready " << initial << "/" << total
              << ", deferred " << elapsed / 1000. << " ms, longest turn " << slowest / 1000. << " ms\n";
    EXPECT_EQ(ready(), std::make_pair(total, total));
    EXPECT_EQ(editor->get_selected_stock_pattern(), selected);
    EXPECT_EQ(changed, 0);
    editor.reset();
    // Closing the second instance while a different tile size is pending
    // must not leave callbacks that touch its images.
    prefs->setInt("/test-pattern-tiles/tileSize", 60);
    {
        PatternEditor another("/test-pattern-tiles", PatternManager::get());
        another.set_document(doc.get());
        EXPECT_EQ(another.get_selected_stock_pattern(), selected);
        context->iteration(false);
    }
    pump();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(StrokeStyleTest, StockPatternRefreshKeepsTheChosenTile)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/test-pattern-redraw/currentSet", 0);
    prefs->setInt("/test-pattern-redraw/tileSize", 40);
    auto doc = SPDocument::createNewDocFromMem(std::string_view("<svg xmlns='http://www.w3.org/2000/svg'/>"));
    ASSERT_TRUE(doc);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    PatternEditor editor("/test-pattern-redraw", PatternManager::get());
    int changes = 0;
    editor.signal_changed().connect([&] { ++changes; });
    // A request partway through startup must still see all the categories.
    StockPaintDocuments::get().preload_one();
    editor.set_document(doc.get());
    auto const first = editor.get_selected_stock_pattern();
    ASSERT_TRUE(first.second);
    auto named = [](Gtk::Widget &widget, std::string_view name) {
        auto id = gtk_buildable_get_buildable_id(GTK_BUILDABLE(widget.gobj()));
        return id && id == name;
    };
    Gtk::FlowBox *stock = nullptr;
    Gtk::ComboBoxText *category = nullptr;
    Gtk::CheckButton *names = nullptr;
    Gtk::Scale *slider = nullptr;
    for (auto list : collect<Gtk::FlowBox>(editor)) if (named(*list, "flowbox")) stock = list;
    for (auto combo : collect<Gtk::ComboBoxText>(editor)) if (named(*combo, "pattern-combo")) category = combo;
    for (auto toggle : collect<Gtk::CheckButton>(editor)) if (named(*toggle, "show-names")) names = toggle;
    for (auto scale : collect<Gtk::Scale>(editor)) if (named(*scale, "tile-slider")) slider = scale;
    ASSERT_TRUE(stock && category && names && slider);
    auto const count = collect<Gtk::Image>(*stock).size();
    ASSERT_GT(count, 10u);
    category->set_active(1);
    EXPECT_NE(collect<Gtk::Image>(*stock).size(), count);
    category->set_active(0);
    EXPECT_EQ(collect<Gtk::Image>(*stock).size(), count);
    ASSERT_TRUE(stock->get_child_at_index(4));
    stock->select_child(*stock->get_child_at_index(4));
    auto const choice = editor.get_selected_stock_pattern();
    ASSERT_NE(choice, first);
    names->set_active(!names->get_active());
    EXPECT_EQ(editor.get_selected_stock_pattern(), choice);
    gboolean handled = false;
    g_signal_emit_by_name(slider->gobj(), "change-value", GTK_SCROLL_JUMP, 8.0, &handled);
    EXPECT_TRUE(handled);
    pump();
    auto const tiles = collect<Gtk::Image>(*stock);
    EXPECT_EQ(tiles.size(), count);
    for (auto tile : tiles) {
        ASSERT_EQ(tile->get_pixel_size(), 70);
        ASSERT_TRUE(tile->get_paintable());
    }
    EXPECT_EQ(editor.get_selected_stock_pattern(), choice);
    EXPECT_EQ(changes, 0);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(StrokeStyleTest, StockPatternImportFollowsThePickerDocument)
{
    if (!std::getenv("PROOF_SHOW_WINDOWS")) GTEST_SKIP() << "Mapped pattern chooser requires a private desktop";
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/pattern-editor/currentSet", 0);
    auto other = SPDocument::createNewDocFromMem(gradient_art("#00ff00"));
    auto doc = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    ASSERT_TRUE(doc && other);
    other->ensureUpToDate();
    doc->ensureUpToDate();
    SPDesktop desktop(other->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    ASSERT_EQ(SP_ACTIVE_DOCUMENT, other.get());

    auto chooser = PaintSwitch::create(true, true, true);
    chooser->set_document(doc.get());
    SPPattern *selected = nullptr;
    chooser->get_pattern_changed().connect([&](SPPattern *pattern, auto &&...) { selected = pattern; });
    Gtk::Window window;
    window.set_child(*chooser);
    window.present();
    pump();
    auto close = scope_exit([&] {
        window.hide();
        window.unset_child();
        chooser->set_desktop(nullptr);
        chooser->set_document(nullptr);
        pump();
    });
    auto const before = sp_repr_save_buf(other->getReprDoc());
    for (auto toggle : collect<Gtk::ToggleButton>(*chooser)) {
        auto icon = gtk_button_get_icon_name(GTK_BUTTON(toggle->gobj()));
        if (icon && std::string_view(icon) == "paint-pattern") {
            toggle->set_active();
            break;
        }
    }
    pump();
    ASSERT_TRUE(selected);
    ASSERT_EQ(selected->document, doc.get());
    EXPECT_EQ(selected->rootPattern()->document, doc.get());
    EXPECT_EQ(get_stock_item(doc.get(), "solid"), doc->getObjectById("solid"));
    auto marker = get_stock_item(doc.get(), "urn:inkscape:marker:ArrowWide", true);
    ASSERT_TRUE(marker);
    EXPECT_EQ(marker->document, doc.get());
    EXPECT_FALSE(get_stock_item(nullptr, "urn:inkscape:marker:ArrowWide", true));
    EXPECT_EQ(sp_repr_save_buf(other->getReprDoc()), before);

    // A late signal cannot relabel a pattern or swatch in the former
    // document, even if the current selection has matching ids.
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    chooser->set_document(other.get());
    chooser->set_desktop(&desktop);
    desktop.getSelection()->set(other->getObjectById("target"));
    DocumentUndo::setUndoSensitive(other.get(), true);
    DocumentUndo::clearUndo(other.get());
    auto connections = connect_selection_paint(*chooser, true, [&] { return &desktop; },
                                                [] { return false; }, 0, [] {});
    auto disconnect = scope_exit([&] { for (auto &connection : connections) connection.disconnect(); });
    chooser->get_pattern_changed().emit(selected, {}, "Foreign", Geom::identity(), Geom::Point(0, 0), true, Geom::Scale(0, 0));
    auto swatch = cast<SPGradient>(doc->getObjectById("solid"));
    auto ramp = cast<SPGradient>(doc->getObjectById("ramp"));
    ASSERT_TRUE(swatch && ramp);
    chooser->get_swatch_changed().emit(swatch, UI::EditOperation::Rename, nullptr, {}, "Foreign");
    chooser->get_gradient_changed().emit(ramp, SP_GRADIENT_TYPE_LINEAR);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_EQ(sp_repr_save_buf(other->getReprDoc()), before);
    EXPECT_FALSE(DocumentUndo::undo(other.get()));
}

TEST_F(StrokeStyleTest, PaintControlsChooseAPatternBeforeTheFirstShape)
{
    if (!std::getenv("PROOF_SHOW_WINDOWS")) GTEST_SKIP() << "Mapped pattern chooser requires a private desktop";
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    prefs->setInt("/pattern-editor/currentSet", 0);
    auto doc = SPDocument::createNewDocFromMem(std::string_view("<svg xmlns='http://www.w3.org/2000/svg'/>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto chooser = PaintSwitch::create(true, true, true);
    chooser->set_desktop(&desktop);
    chooser->set_document(doc.get());
    int changed = 0;
    auto connections = connect_selection_paint(*chooser, true, [&] { return &desktop; },
                                                [] { return false; }, 0, [&] { ++changed; });
    Gtk::Window window;
    window.set_child(*chooser);
    window.present();
    pump();
    auto close = scope_exit([&] {
        for (auto &connection : connections) connection.disconnect();
        window.hide();
        window.unset_child();
        chooser->set_desktop(nullptr);
        chooser->set_document(nullptr);
        pump();
    });
    Gtk::ToggleButton *button = nullptr;
    for (auto toggle : collect<Gtk::ToggleButton>(*chooser)) {
        auto icon = gtk_button_get_icon_name(GTK_BUTTON(toggle->gobj()));
        if (icon && std::string_view(icon) == "paint-pattern") button = toggle;
    }
    ASSERT_TRUE(button && button->get_mapped());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    button->set_active();
    pump();
    EXPECT_EQ(changed, 1);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    auto first = finish_painted_rect(desktop, "first", "5", "33");
    ASSERT_TRUE(first);
    auto link = cast<SPPattern>(first->style->getFillPaintServer());
    ASSERT_TRUE(link && link->rootPattern() != link);
    EXPECT_EQ(link->rootPattern()->document, doc.get());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(StrokeStyleTest, PaintControlsStartAGradientWithoutArtwork)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    auto doc = SPDocument::createNewDocFromMem(std::string_view("<svg xmlns='http://www.w3.org/2000/svg'/>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    sp_repr_css_set_property(desktop.current, "fill", "#1234ab");
    auto chooser = PaintSwitch::create(true, true, true);
    chooser->set_desktop(&desktop);
    chooser->set_document(doc.get());
    int refreshed = 0;
    auto connections = connect_selection_paint(*chooser, true, [&] { return &desktop; },
                                                [] { return false; }, 0, [&] { ++refreshed; });
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    chooser->get_gradient_changed().emit(nullptr, SP_GRADIENT_TYPE_RADIAL);
    EXPECT_EQ(refreshed, 1);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);

    auto node = doc->getReprDoc()->createElement("svg:rect");
    node->setAttribute("width", "24");
    node->setAttribute("height", "10");
    doc->getReprRoot()->appendChild(node);
    GC::release(node);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectByRepr(node));
    ASSERT_TRUE(item);
    apply_creation_paints(&desktop, item, "/tools/shapes/rect");
    ASSERT_TRUE(is<SPRadialGradient>(item->style->getFillPaintServer()));
    auto const stops = gradient_stops(*item, true);
    ASSERT_EQ(stops.size(), 2u);
    EXPECT_EQ(stops.front().second, 0x1234abffu);
    EXPECT_EQ(stops.back().second, 0x1234abffu);
    for (auto &connection : connections) connection.disconnect();
    chooser->set_desktop(nullptr);
    chooser->set_document(nullptr);
}

TEST_F(StrokeStyleTest, PaintControlsDrawTwoShapesFromOneGradientDefault)
{
    using Command = FillStrokeControls::Command;
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    constexpr auto path = "/tools/shapes/rect";
    prefs->setString("/tools/shapes/rect/usecurrent", "rect");
    prefs->setString("/desktop/rect/style", "fill:#ff00ff;stroke:none;stroke-width:2");
    auto doc = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto source = doc->getObjectById("source");
    ASSERT_TRUE(source);
    auto const ramp = gradient_stops(*source, true);
    auto const glow = gradient_stops(*source, false);
    ASSERT_EQ(ramp.size(), 3u);
    ASSERT_EQ(glow.size(), 2u);
    auto select = desktop.getSelection();
    select->set(source);
    select->clear();
    pump();

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    auto const preference = prefs->getString("/desktop/rect/style");
    auto current = [&] {
        Glib::ustring css;
        sp_repr_css_write_string(desktop.current, css);
        return css;
    };
    auto const prior = current();
    controls.execute(Command::Gradient);
    controls.execute(Command::ToggleTarget);
    controls.execute(Command::Gradient);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_EQ(prefs->getString("/desktop/rect/style"), preference);
    EXPECT_EQ(current(), prior);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    auto draw = [&](char const *id, char const *x, char const *width) {
        auto node = doc->getReprDoc()->createElement("svg:rect");
        desktop.applyCurrentOrToolStyle(node, path, false);
        node->setAttribute("id", id);
        node->setAttribute("x", x);
        node->setAttribute("width", width);
        node->setAttribute("height", "8");
        doc->getReprRoot()->appendChild(node);
        GC::release(node);
        auto item = cast<SPItem>(doc->getObjectById(id));
        doc->ensureUpToDate();
        apply_creation_paints(&desktop, item, path);
        select->set(item);
        DocumentUndo::done(doc.get(), RC_("Undo", "Create rectangle"), "");
        select->clear();
        return item;
    };
    auto first = draw("first", "2", "18");
    ASSERT_TRUE(first);
    auto const once = sp_repr_save_buf(doc->getReprDoc());
    auto second = draw("second", "36", "60");
    ASSERT_TRUE(second);
    auto server = [](SPItem *item, bool fill) {
        auto paint = item->style->getFillOrStroke(fill);
        return paint->isPaintserver() ? cast<SPGradient>(paint->href->getObject()) : nullptr;
    };
    for (bool fill : {true, false}) {
        auto a = server(first, fill), b = server(second, fill);
        ASSERT_TRUE(a && b);
        EXPECT_NE(a, b);
        EXPECT_EQ(a->getVector(), b->getVector());
        EXPECT_NE(a->getVector(), server(cast<SPItem>(source), fill)->getVector());
        EXPECT_NE(a->getGradientGeom(), b->getGradientGeom());
        EXPECT_EQ(gradient_stops(*first, fill), fill ? ramp : glow);
        EXPECT_EQ(gradient_stops(*second, fill), fill ? ramp : glow);
        EXPECT_EQ(is<SPRadialGradient>(a), !fill);
    }
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    reopened->ensureUpToDate();
    for (auto id : {"first", "second"}) {
        auto copy = reopened->getObjectById(id);
        ASSERT_TRUE(copy);
        EXPECT_EQ(gradient_stops(*copy, true), ramp);
        EXPECT_EQ(gradient_stops(*copy, false), glow);
    }
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), once);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    // Both collected vectors are gone. The next shape gets fresh ones.
    auto third = draw("third", "2", "30");
    ASSERT_TRUE(third);
    EXPECT_EQ(gradient_stops(*third, true), ramp);
    EXPECT_EQ(gradient_stops(*third, false), glow);
    EXPECT_EQ(prefs->getString("/desktop/rect/style"), preference);
    EXPECT_EQ(current(), prior);

    controls.execute(Command::None); // Only the stroke.
    controls.execute(Command::Swap);
    auto swapped = draw("swapped", "2", "24");
    ASSERT_TRUE(swapped);
    EXPECT_TRUE(gradient_stops(*swapped, true).empty());
    EXPECT_EQ(gradient_stops(*swapped, false), ramp);
    prefs->setString("/tools/shapes/rect/usecurrent", "0");
    auto fixed = draw("fixed", "3", "25");
    ASSERT_TRUE(fixed);
    EXPECT_FALSE(server(fixed, false));
    prefs->setString("/tools/shapes/rect/usecurrent", "1");
    controls.execute(Command::Defaults);
    auto plain = draw("plain", "3", "25");
    ASSERT_TRUE(plain);
    EXPECT_FALSE(server(plain, true));
    EXPECT_FALSE(server(plain, false));
}

TEST_F(StrokeStyleTest, PaintControlsFitNewPenAndPencilPathsOnly)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    auto svg = gradient_art("#1478ee");
    svg.insert(svg.rfind("</svg>"),
               "<path id='existing' d='M5,54h70' style='fill:none;stroke:#ba33ee;stroke-width:3'/>");
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto source = doc->getObjectById("source");
    ASSERT_TRUE(source);
    auto ramp = gradient_stops(*source, true);
    auto glow = gradient_stops(*source, false);
    ASSERT_EQ(ramp.size(), 3u);
    ASSERT_EQ(glow.size(), 2u);
    ASSERT_TRUE(set_creation_gradient(&desktop, true, cast<SPGradient>(doc->getObjectById("ramp")), false));
    ASSERT_TRUE(set_creation_gradient(&desktop, false, cast<SPGradient>(doc->getObjectById("glow")), true));
    auto selection = desktop.getSelection();
    for (auto kind : {"pen", "pencil"}) {
        SCOPED_TRACE(kind);
        auto tool = std::string("/tools/freehand/") + kind;
        prefs->setString(tool + "/usecurrent", "path");
        prefs->setInt(tool + "/shape", 0);
        prefs->setInt(tool + "/freehand-mode", 0);
        prefs->setBool(tool + "/pressure", false);
        prefs->setString("/desktop/path/style", "fill:none;stroke:none;stroke-width:4");
        desktop.setTool(tool);
        auto dc = dynamic_cast<UI::Tools::FreehandBase *>(desktop.getTool());
        ASSERT_TRUE(dc);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::clearUndo(doc.get());
        auto const original = sp_repr_save_buf(doc->getReprDoc());
        for (auto d : {"M10 18L32 37L70 22Z", "M12 43H75", "M65 11V77"}) {
            SCOPED_TRACE(d);
            ASSERT_FALSE(dc->white_item);
            *dc->green_curve = sp_svg_read_pathv(d);
            UI::Tools::spdc_concat_colors_and_flush(dc, false);
            auto path = selection->singleItem();
            ASSERT_TRUE(path);
            ASSERT_EQ(gradient_stops(*path, false), glow);
            auto stroke = cast<SPRadialGradient>(path->style->getStrokePaintServer());
            ASSERT_TRUE(stroke);
            auto bounds = path->visualBounds();
            ASSERT_TRUE(bounds);
            EXPECT_NEAR(stroke->r.computed, bounds->width() / 2, 1e-4);
            EXPECT_NEAR(stroke->r.computed * stroke->gradientTransform[3], bounds->height() / 2, 1e-4);
            if (std::string_view(d).ends_with("Z")) {
                EXPECT_EQ(gradient_stops(*path, true), ramp);
            } else {
                EXPECT_FALSE(path->style->getFillPaintServer());
            }
            selection->clear();
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        }

        // Continuing the selected path (including adding a subpath with
        // Shift) must never pick up either of the new drawing defaults.
        auto existing = cast<SPItem>(doc->getObjectById("existing"));
        ASSERT_TRUE(existing);
        selection->set(existing);
        ASSERT_EQ(dc->white_item, existing);
        auto before = std::string(existing->getAttribute("d"));
        *dc->green_curve = sp_svg_read_pathv("M15 20L48 36");
        UI::Tools::spdc_concat_colors_and_flush(dc, false);
        ASSERT_EQ(selection->singleItem(), existing);
        EXPECT_NE(existing->getAttribute("d"), before);
        EXPECT_FALSE(existing->style->getFillPaintServer());
        ASSERT_TRUE(existing->style->stroke.isColor());
        EXPECT_EQ(existing->style->stroke.getColor().toRGBA(), 0xba33eeffu);
        selection->clear();
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
}

TEST_F(StrokeStyleTest, PaintControlsFitWhenEachShapeToolFinishes)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    prefs->setInt("/options/dragtolerance/value", 0);
    auto doc = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    auto vector = cast<SPGradient>(doc->getObjectById("ramp"));
    auto source = doc->getObjectById("source");
    ASSERT_TRUE(source && vector);
    auto const ramp = gradient_stops(*source, true);
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_TRUE(set_creation_gradient(&desktop, true, vector, false));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    for (auto kind : {"rect", "arc", "star", "spiral"}) {
        SCOPED_TRACE(kind);
        auto const tool = std::string("/tools/shapes/") + kind;
        prefs->setString(tool + "/usecurrent", kind);
        desktop.setTool(tool);
        auto shape = desktop.getTool();
        ASSERT_TRUE(shape);
        doc->ensureUpToDate();
        desktop.getCanvasDrawing()->get_drawing()->update();
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        ButtonPressEvent press;
        press.num_press = 1;
        press.button = 1;
        press.pos = desktop.d2w({20, 25});
        ASSERT_TRUE(shape->root_handler(press));
        MotionEvent drag;
        drag.pos = desktop.d2w({58, 52});
        drag.modifiers = GDK_BUTTON1_MASK;
        ASSERT_TRUE(shape->root_handler(drag));
        ButtonReleaseEvent release;
        release.button = 1;
        release.pos = drag.pos;
        ASSERT_TRUE(shape->root_handler(release));
        doc->ensureUpToDate();
        auto drawn = desktop.getSelection()->singleItem();
        ASSERT_TRUE(drawn);
        EXPECT_EQ(gradient_stops(*drawn, true), ramp);
        auto fill = cast<SPLinearGradient>(drawn->style->getFillPaintServer());
        ASSERT_TRUE(fill);
        EXPECT_EQ(fill->getVector(), vector);
        auto const box = drawn->geometricBounds();
        ASSERT_TRUE(box);
        auto const matrix = fill->get_gs2d_matrix(Geom::identity(), *box);
        auto const a = Geom::Point(fill->x1.computed, fill->y1.computed) * matrix;
        auto const b = Geom::Point(fill->x2.computed, fill->y2.computed) * matrix;
        EXPECT_GE(Geom::distance(a, b), box->width() / 2);
        desktop.getSelection()->clear();
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    }
}

TEST_F(StrokeStyleTest, PaintControlsForgetGradientsOfReplacedDocument)
{
    using Command = FillStrokeControls::Command;
    auto restore = Preferences::get()->temporaryPreferences();
    // The same ids with other colors: a remembered id would find the wrong gradient.
    auto first = SPDocument::createNewDocFromMem(gradient_art("#ff0000"));
    auto next = SPDocument::createNewDocFromMem(gradient_art("#008000"));
    ASSERT_TRUE(first && next);
    first->ensureUpToDate();
    next->ensureUpToDate();
    SPDesktop desktop(first->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    FillStrokeControls controls;
    controls.setDesktop(&desktop);
    desktop.getSelection()->set(first->getObjectById("source"));
    pump();
    desktop.getSelection()->clear();
    controls.execute(Command::Gradient);
    desktop.setDocument(next.get());
    pump();
    first.reset(); // As when a file is opened in its place: nothing may still point into it.

    auto source = next->getObjectById("source");
    auto target = next->getObjectById("target");
    ASSERT_TRUE(source && target);
    DocumentUndo::setUndoSensitive(next.get(), true);
    DocumentUndo::clearUndo(next.get());
    DocumentUndo::clearRedo(next.get());
    auto const before = sp_repr_save_buf(next->getReprDoc());
    Preferences::get()->setString("/tools/shapes/rect/usecurrent", "1");
    apply_creation_paints(&desktop, cast<SPItem>(target), "/tools/shapes/rect");
    EXPECT_EQ(sp_repr_save_buf(next->getReprDoc()), before);
    desktop.getSelection()->set(target);
    controls.execute(Command::Gradient);
    next->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(next->getReprDoc()), before);
    EXPECT_FALSE(DocumentUndo::undo(next.get()));

    // The new document's own gradient is remembered as usual.
    desktop.getSelection()->set(source);
    desktop.getSelection()->set(target);
    controls.execute(Command::Gradient);
    next->ensureUpToDate();
    auto const own = gradient_stops(*source, true);
    ASSERT_EQ(own.size(), 3u);
    EXPECT_EQ(gradient_stops(*target, true), own);
}

TEST_F(StrokeStyleTest, PaintOpacityExpressionsPreserveOtherChannelsAndUndo)
{
    auto restore = Preferences::get()->temporaryPreferences();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <rect id="solid" width="50" height="50"
          style="fill:#123456;fill-opacity:0.876543;stroke:#654321;stroke-opacity:0.456789;opacity:0.734567"/>
      </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(doc.get());
    paint.set_desktop(&desktop);
    auto detach = scope_exit([&] { paint.set_desktop(nullptr); });
    paint.update_from_object(doc->getObjectById("solid"));
    pump();
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    DocumentUndo::clearRedo(doc.get());
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto channels = [&] {
        auto style = doc->getObjectById("solid")->style;
        return std::array{style->fill_opacity.as_double(), style->stroke_opacity.as_double(), style->opacity.as_double()};
    };
    auto const original = channels();
    auto const spins = collect<InkSpinButton>(grid);
    auto check = [&](char const *name, unsigned channel, char const *expression, double expected) {
        SCOPED_TRACE(name);
        InkSpinButton *spin = nullptr;
        for (auto candidate : spins) if (candidate->get_name() == name) spin = candidate;
        ASSERT_TRUE(spin);
        auto const adjustment = spin->get_adjustment();
        if (channel == 2) {
            auto scale = dynamic_cast<SpinScale *>(spin->get_parent());
            ASSERT_TRUE(scale);
            EXPECT_EQ(scale->get_adjustment(), adjustment);
        }
        EXPECT_EQ(adjustment->get_lower(), 0);
        EXPECT_EQ(adjustment->get_upper(), 100);
        EXPECT_DOUBLE_EQ(adjustment->get_value(), original[channel] * 100);
        EXPECT_DOUBLE_EQ(spin->get_value(), original[channel]);
        leave_entry(*spin); // A rounded display must not replace the full stored opacity.
        auto entries = collect<Gtk::Entry>(*spin);
        ASSERT_EQ(entries.size(), 1u);
        auto editor = entries.front();
        for (auto input : {"6*", "6/", "6+", "1/0", "6mm", "-1%", "100.01%", ""}) {
            SCOPED_TRACE(input);
            editor->set_visible(true);
            editor->set_text(input);
            g_signal_emit_by_name(editor->gobj(), "activate");
            EXPECT_EQ(editor->get_text(), input);
            EXPECT_EQ(desktop.messageStack()->currentMessageType(), WARNING_MESSAGE);
            leave_entry(*spin);
            EXPECT_DOUBLE_EQ(spin->get_value(), original[channel]);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        }
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));

        editor->set_text(expression);
        leave_entry(*spin);
        doc->ensureUpToDate();
        auto const after = channels();
        for (unsigned i = 0; i < after.size(); ++i) {
            EXPECT_NEAR(after[i], i == channel ? expected : original[i], 1e-6);
        }
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        paint.update_from_object(doc->getObjectById("solid"));
    };
    check("PaintFillOpacity", 0, "50.1234% / 2", .250617);
    check("PaintStrokeOpacity", 1, "2^3:2 - 4", 0.);
    check("PaintObjectOpacity", 2, "100% - 12.5", .875);
}

TEST_F(StrokeStyleTest, PaintAttributeRefreshAndUntouchedEntriesPreserveDocumentAndUndo)
{
    // Marker controls create a shared ColorNotebook that expects an active desktop.
    // Keep its document separate: an unshown desktop has no title widget for save notifications.
    auto desktop_document = SPDocument::createNewDoc(nullptr, true);
    ASSERT_TRUE(desktop_document);
    SPDesktop desktop(desktop_document->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister_desktop = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });

    std::string const svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
      <rect id="solid" width="10" height="10"
        style="fill:#123456;fill-opacity:0.876543;stroke:#654321;stroke-width:1.23456789;stroke-miterlimit:7.123456;opacity:0.734567"/>
      <rect id="dashed" x="20" width="10" height="10"
        style="fill:none;stroke:#123456;stroke-width:2;stroke-dasharray:3,7;stroke-dashoffset:0.23456789;stroke-linecap:round;paint-order:stroke fill markers"/>
    </svg>)";
    auto document = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(document);
    document->ensureUpToDate();
    InkPropertyGrid grid;
    PaintAttribute paint(PaintAttribute::AllParts, 0);
    paint.insert_widgets(grid);
    paint.set_document(document.get());

    DocumentUndo::setUndoSensitive(document.get(), true);
    DocumentUndo::clearUndo(document.get());
    DocumentUndo::clearRedo(document.get());
    document->setModifiedSinceSave(false);
    auto before = sp_repr_save_buf(document->getReprDoc());
    for (auto id : {"dashed", "solid", "dashed", "solid"}) {
        paint.update_from_object(document->getObjectById(id));
        pump();
        for (auto spin : collect<InkSpinButton>(grid)) {
            leave_entry(*spin);
        }
        pump();
        EXPECT_EQ(sp_repr_save_buf(document->getReprDoc()), before);
        EXPECT_FALSE(document->isModifiedSinceSave());
    }
    EXPECT_FALSE(DocumentUndo::undo(document.get()));
    EXPECT_FALSE(DocumentUndo::redo(document.get()));
}

} // namespace
