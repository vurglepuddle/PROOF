// SPDX-License-Identifier: GPL-2.0-or-later
// Render Direct Selection controls to memory without physical input.
// Only the grouped popup cases need a window. They require PROOF_SHOW_WINDOWS=1.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <gtest/gtest.h>
#include <giomm/simpleactiongroup.h>
#include <glibmm/main.h>
#include <glibmm/i18n.h>
#include <gtkmm/application.h>
#include <gtkmm/button.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/popover.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/window.h>

#include "box-frame.h"
#include "desktop.h"
#include "desktop-test-application.h"
#include "display/control/canvas-item-drawing.h"
#include "display/control/canvas-item-group.h"
#include "display/control/font-highlight.h"
#include "display/drawing.h"
#include "document-undo.h"
#include "document.h"
#include "filter-chemistry.h"
#include "inkscape.h"
#include "layer-manager.h"
#include "libnrtype/Layout-TNG.h"
#include "text-editing.h"
#include "message-stack.h"
#include "object/clip-actions.h"
#include "object/sp-clippath.h"
#include "object/sp-item.h"
#include "object/sp-namedview.h"
#include "object/sp-path.h"
#include "object/sp-rect.h"
#include "preferences.h"
#include "preflight/report.h"
#include "selcue.h"
#include "style.h"
#include "selection-chemistry.h"
#include "selection.h"
#include "svg/svg.h"
#include "ui/dialog/objects.h"
#include "ui/knot/knot.h"
#include "ui/knot/knot-holder.h"
#include "ui/knot/knot-holder-entity.h"
#include "ui/shape-editor.h"
#include "ui/shortcuts.h"
#include "ui/toolbar/text-toolbar.h"
#include "ui/tools/text-tool.h"
#include "ui/tool/control-point-selection.h"
#include "ui/tool/live-corners.h"
#include "ui/tool/node.h"
#include "ui/tool/path-manipulator.h"
#include "ui/tools/node-tool.h"
#include "ui/widget/canvas.h"
#include "ui/widget/events/canvas-event.h"
#include "ui/widget/font-size-selector.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/unit-menu.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace Inkscape {
namespace {

constexpr int width = 320, height = 200;
constexpr uint32_t cyan = 0xff00ffff; // Cairo ARGB32

auto render(CanvasItem &item, int scale = 1)
{
    auto image = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, width * scale, height * scale);
    cairo_surface_set_device_scale(image->cobj(), scale, scale);
    CanvasItemBuffer buffer{Geom::IntRect(0, 0, width, height), scale, Cairo::Context::create(image), false};
    item.update(true);
    item.render(buffer);
    image->flush();
    return image;
}

uint32_t pixel(Cairo::ImageSurface &image, int x, int y)
{
    uint32_t value;
    std::memcpy(&value, image.get_data() + image.get_stride() * y + x * sizeof(value), sizeof(value));
    return value;
}

class TypeSelectionCues : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (g_strcmp0(g_getenv("INKSCAPE_TEST_GUI"), "1")) GTEST_SKIP() << "Set INKSCAPE_TEST_GUI=1";
        static bool const initialized = [] {
            init_desktop_test_application("TypeSelectionCues");
            UI::Widget::register_all();
            return true;
        }();
        (void)initialized;
        doc = SPDocument::createNewDocFromMem(std::string_view(
            "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
            "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd'>"
            "<g style='font-family:monospace;font-size:20px;line-height:1.5'>"
            "<text id='point' x='20' y='40'><tspan sodipodi:role='line' x='20' y='40'>Alpha</tspan>"
            "<tspan sodipodi:role='line' x='20' y='70'>Beta</tspan></text>"
            "<text id='inline' x='20' y='40' style='inline-size:120px'>Line</text>"
            "<text id='shear' x='20' y='40' transform='matrix(1 .5 0 1 8 5)'>Slanted</text>"
            "<text id='vertical' x='20' y='40' transform='matrix(0 1 -1 0 140 0)'>Vertical</text>"
            "<text id='child-y' x='20'><tspan y='80'>Alpha</tspan></text>"
            "<text id='wrapped-child-y' x='20' style='inline-size:120px;white-space:pre-wrap' "
            "transform='matrix(0 1 -1 0 200 10)'><tspan y='80'>Alpha Beta Gamma</tspan></text>"
            "<text id='vertical-child-x' y='20' style='writing-mode:vertical-rl;inline-size:120px'>"
            "<tspan x='180'>Alpha</tspan></text>"
            "<text id='nested-dy' x='20'><tspan y='50'><tspan dy='30'>Alpha</tspan></tspan></text>"
            "<g transform='translate(20 10)'><text id='turned-dy' x='20' transform='matrix(0 1 -1 0 200 0)'>"
            "<tspan y='50' dy='30'>Alpha</tspan></text></g>"
            "<text id='vertical-dx' y='20' style='writing-mode:vertical-rl'>"
            "<tspan x='210' dx='-30'>Alpha</tspan></text>"
            "<text id='explicit-zero' x='20' y='0'><tspan y='80'>Alpha</tspan></text>"
            "</g>"
            "<text id='first' x='20' y='120' font-size='20'>First</text>"
            "<text id='hidden' display='none'>Hidden</text>"
            "<text id='locked' sodipodi:insensitive='1'>Locked</text>"
            "<text id='second' x='20' y='160' font-size='20'>Second</text>"
            "<path id='path' d='M10 10 L50 10 L50 50 Z'/>"
            "</svg>"));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
    }

    void activate()
    {
        auto prefs = Preferences::get();
        prefs->setInt("/options/grabsize/value", 3);
        prefs->setInt("/options/selcue/value", SelCue::MARK);
        prefs->setBool("/tools/nodes/selcue", true);
        desktop = std::make_unique<SPDesktop>(doc->getNamedView());
        INKSCAPE.add_desktop(desktop.get());
        desktop->setTool("/tools/nodes");
        controls = desktop->getCanvasControls();
    }

    void dragTransformedClip(bool grouped);
    enum class CornerAction { Click, AcceptPopup, ChangeStyle, ClosePending, CalculateRadius, InvalidRadius,
                              ReleasePeer, ReleaseLeader, ReplacePeer };
    void groupedCorners(CornerAction action);

    void dragCorner(Geom::Point from, Geom::Point delta)
    {
        // Start outside the painted circle, within its additional two pixels.
        from -= Geom::Point(5, 0);
        auto widget = controls->pick_item(desktop->doc2dt(from));
        ASSERT_TRUE(widget);
        ASSERT_EQ(widget->get_name(), "CanvasItemCtrl:LiveCorner");
        ButtonPressEvent press;
        press.button = 1;
        press.pos = desktop->d2w(desktop->doc2dt(from));
        ASSERT_TRUE(widget->handle_event(press));
        MotionEvent drag;
        drag.pos = desktop->d2w(desktop->doc2dt(from + delta));
        drag.modifiers = GDK_BUTTON1_MASK;
        EXPECT_TRUE(widget->handle_event(drag));
        ButtonReleaseEvent release;
        release.button = 1;
        release.pos = drag.pos;
        release.modifiers = drag.modifiers;
        EXPECT_TRUE(widget->handle_event(release));
        doc->ensureUpToDate();
    }


    /// Press, move and release the first button between document points. Equal points only click.
    void dragPointer(Geom::Point from, Geom::Point to, unsigned modifiers = 0)
    {
        auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
        ASSERT_TRUE(nodes);
        desktop->getCanvasDrawing()->get_drawing()->update();
        ButtonPressEvent press;
        press.button = 1;
        press.modifiers = modifiers;
        press.pos = desktop->d2w(desktop->doc2dt(from));
        ASSERT_TRUE(nodes->root_handler(press));
        ButtonReleaseEvent release;
        release.button = 1;
        release.modifiers = modifiers | GDK_BUTTON1_MASK;
        release.pos = desktop->d2w(desktop->doc2dt(to));
        if (from != to) {
            MotionEvent move;
            move.modifiers = release.modifiers;
            move.pos = release.pos;
            ASSERT_TRUE(nodes->root_handler(move));
        }
        ASSERT_TRUE(nodes->root_handler(release));
        doc->ensureUpToDate();
    }

    void selectInlineKnot(char const *id, SPKnot *&knot)
    {
        auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
        ASSERT_TRUE(nodes);
        auto item = cast<SPItem>(doc->getObjectById(id));
        ASSERT_TRUE(item);
        desktop->getSelection()->set(item);
        auto const it = nodes->_shape_editors.find(item);
        ASSERT_NE(it, nodes->_shape_editors.end());
        auto const &holder = it->second->knotholder;
        ASSERT_TRUE(holder);
        // All holders also install two normally hidden filter controls.
        knot = nullptr;
        for (auto entity : holder->entity) {
            if (entity->knot->ctrl->get_name() != "CanvasItemCtrl:Knot:Text:inlinesize") continue;
            ASSERT_FALSE(knot);
            knot = entity->knot;
        }
        ASSERT_TRUE(knot);
    }

    void TearDown() override
    {
        if (desktop) INKSCAPE.remove_desktop(desktop.get());
    }

    std::unique_ptr<SPDocument> doc;
    std::unique_ptr<SPDesktop> desktop;
    CanvasItemGroup *controls = nullptr;
};

TEST_F(TypeSelectionCues, CharacterShortcutsRespectTheActiveKeymap)
{
    auto prefs = Preferences::get();
    auto &keys = Shortcuts::getInstance(false);
    auto reset_keys = scope_exit([&] { keys.init(); });
    auto restore = prefs->temporaryPreferences();
    auto load = [&](char const *file) {
        prefs->setString("/options/kbshortcuts/shortcutfile", std::string(INKSCAPE_SHARE_DIR "/keys/") + file);
        keys.init();
    };
    load("default.xml");
    using UI::Tools::TextTool;
    auto ctrl = GDK_CONTROL_MASK;
    auto both = static_cast<GdkModifierType>(ctrl | GDK_SHIFT_MASK);
    auto all = static_cast<GdkModifierType>(both | GDK_ALT_MASK);
    for (unsigned key : {GDK_KEY_equal, GDK_KEY_plus, GDK_KEY_KP_Add}) {
        EXPECT_EQ(TextTool::scriptAction(key, both), "win.text-superscript");
        EXPECT_EQ(TextTool::scriptAction(key, all), "win.text-subscript");
        EXPECT_TRUE(TextTool::scriptAction(key, ctrl).empty());
        EXPECT_TRUE(TextTool::scriptAction(key, GDK_SHIFT_MASK).empty());
        EXPECT_TRUE(TextTool::scriptAction(key, static_cast<GdkModifierType>(0)).empty());
    }
    EXPECT_TRUE(TextTool::scriptAction(GDK_KEY_b, both).empty());
    EXPECT_TRUE(keys.get_triggers("win.text-all-caps").empty());
    EXPECT_TRUE(keys.get_triggers("win.text-small-caps").empty());
    auto trigger = [](char const *key) { return Gtk::AccelKey(key).get_abbrev(); };
    EXPECT_EQ(keys.get_actions(trigger("<Primary>plus")), std::vector<Glib::ustring>{"app.path-union"});
    EXPECT_EQ(keys.get_actions(trigger("<Primary>equal")), std::vector<Glib::ustring>{"win.canvas-zoom-in"});
    load("inkscape.xml");
    EXPECT_TRUE(TextTool::scriptAction(GDK_KEY_plus, both).empty());
    EXPECT_TRUE(TextTool::scriptAction(GDK_KEY_KP_Add, all).empty());
}

TEST_F(TypeSelectionCues, CharacterActionsAtCaretAndAcrossMixedRuns)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='260' height='110'>"
        "<text id='type' x='10' y='40' font-size='20'>a"
        "<tspan style='text-transform:uppercase;font-variant-position:super'>b</tspan>"
        "<tspan style='font-variant-caps:small-caps;font-variant-position:sub'>c</tspan>de</text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("type"));
    ASSERT_TRUE(item);
    activate();
    desktop->getSelection()->set(item);
    desktop->setTool("/tools/text");
    auto tool = SP_TEXT_CONTEXT(desktop->getTool());
    ASSERT_TRUE(tool && tool->textItem() == item);
    UI::Toolbar::TextToolbar toolbar;
    toolbar.setDesktop(desktop.get());
    auto cleanup = scope_exit([&] { toolbar.setDesktop(nullptr); desktop->setTool("/tools/select"); });
    auto actions = Gio::SimpleActionGroup::create();
    UI::Toolbar::TextToolbar::add_character_actions(*actions, [&] { return &toolbar; });
    toolbar.insert_action_group("win", actions);
    auto select = [&](int a, int b) {
        auto layout = te_get_layout(item);
        tool->text_sel_start = layout->charIndexToIterator(a);
        tool->text_sel_end = layout->charIndexToIterator(b);
        desktop->emit_text_cursor_moved(tool);
    };
    auto state = [&](int index) {
        auto style = sp_te_style_at_position(item, te_get_layout(item)->charIndexToIterator(index));
        return (style->text_transform.computed == SP_CSS_TEXT_TRANSFORM_UPPERCASE ? 1 : 0) |
               (style->font_variant_caps.computed == SP_CSS_FONT_VARIANT_CAPS_SMALL ? 2 : 0) |
               (style->font_variant_position.computed == SP_CSS_FONT_VARIANT_POSITION_SUPER ? 4 : 0) |
               (style->font_variant_position.computed == SP_CSS_FONT_VARIANT_POSITION_SUB ? 8 : 0);
    };
    ASSERT_EQ(state(1), 1 | 4);
    ASSERT_EQ(state(2), 2 | 8);
    auto original = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    auto undo = [&] {
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    };

    struct Toggle { char const *action; int flag; };
    for (auto [action, flag] : {Toggle{"win.text-all-caps", 1}, Toggle{"win.text-small-caps", 2},
                               Toggle{"win.text-superscript", 4}, Toggle{"win.text-subscript", 8}}) {
        SCOPED_TRACE(action);
        auto const mask = flag < 4 ? 3 : 12;
        select(4, 4);
        ASSERT_TRUE(toolbar.activate_action(action));
        EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
        tool->insertText("q+=7");
        doc->ensureUpToDate();
        EXPECT_EQ(sp_te_get_string_multiline(item), "abcdq+=7e");
        for (int i = 4; i < 8; ++i) EXPECT_EQ(state(i), flag);
        EXPECT_EQ(state(3), 0);
        EXPECT_EQ(state(8), 0);
        undo();

        select(4, 1);
        ASSERT_TRUE(toolbar.activate_action(action));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_te_get_string_multiline(item), "abcde");
        EXPECT_EQ(state(0), 0);
        EXPECT_EQ(state(1), flag | ((1 | 4) & ~mask));
        EXPECT_EQ(state(2), flag | ((2 | 8) & ~mask));
        EXPECT_EQ(state(3), flag);
        EXPECT_EQ(state(4), 0);
        undo();
    }

    // As in the live control, selecting the complete story applies the
    // button to the existing letters. A second press clears that mode.
    select(0, 5);
    ASSERT_TRUE(toolbar.activate_action("win.text-all-caps"));
    doc->ensureUpToDate();
    for (int i = 0; i < 5; ++i) EXPECT_EQ(state(i) & 3, 1);
    ASSERT_TRUE(toolbar.activate_action("win.text-all-caps"));
    doc->ensureUpToDate();
    for (int i = 0; i < 5; ++i) EXPECT_EQ(state(i) & 3, 0);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    undo();

    select(4, 4);
    ASSERT_TRUE(toolbar.activate_action("win.text-superscript"));
    ASSERT_TRUE(toolbar.activate_action("win.text-subscript"));
    ASSERT_TRUE(toolbar.activate_action("win.text-all-caps"));
    tool->insertText("x");
    doc->ensureUpToDate();
    EXPECT_EQ(state(4), 1 | 8);
    tool->placeCursor(item, te_get_layout(item)->begin());
    tool->insertText("+");
    doc->ensureUpToDate();
    EXPECT_EQ(state(0), 0);
    EXPECT_EQ(sp_te_get_string_multiline(item), "+abcdxe");
}

// Exercise the toolbar's actual InkSpinButton entries without sending keyboard input.
GtkWidget *spacing_entry(GtkWidget *widget, char const *id)
{
    if (!g_strcmp0(gtk_buildable_get_buildable_id(GTK_BUILDABLE(widget)), id)) {
        for (auto child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
            if (GTK_IS_ENTRY(child)) return child;
        }
    }
    for (auto child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        if (auto entry = spacing_entry(child, id)) return entry;
    }
    return nullptr;
}

void enter_spacing(GtkWidget *entry, char const *text, bool leave = false)
{
    gtk_widget_set_visible(entry, true);
    gtk_editable_set_text(GTK_EDITABLE(entry), text);
    if (!leave) {
        g_signal_emit_by_name(entry, "activate");
        return;
    }
    auto controllers = gtk_widget_observe_controllers(gtk_widget_get_parent(entry));
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_FOCUS(controller)) g_signal_emit_by_name(controller, "leave");
        g_object_unref(controller);
    }
    g_object_unref(controllers);
}

TEST_F(TypeSelectionCues, TextSpacingCalculationsOnlyAffectSelectedCharacters)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='260' height='110'>"
        "<text id='type' x='10' y='40' font-size='20'>AB CDE</text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("type"));
    ASSERT_TRUE(item);
    activate();
    desktop->getSelection()->set(item);
    desktop->setTool("/tools/text");
    auto tool = SP_TEXT_CONTEXT(desktop->getTool());
    ASSERT_TRUE(tool && tool->textItem() == item);
    UI::Toolbar::TextToolbar toolbar;
    toolbar.setDesktop(desktop.get());
    auto cleanup = scope_exit([&] { toolbar.setDesktop(nullptr); desktop->setTool("/tools/select"); });
    auto letters = spacing_entry(GTK_WIDGET(toolbar.gobj()), "_letter_spacing_item");
    auto words = spacing_entry(GTK_WIDGET(toolbar.gobj()), "_word_spacing_item");
    ASSERT_TRUE(letters && words);
    auto select = [&] {
        auto layout = te_get_layout(item);
        tool->text_sel_start = layout->charIndexToIterator(5);
        tool->text_sel_end = layout->charIndexToIterator(1);
        desktop->emit_text_cursor_moved(tool);
    };
    select();
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    doc->setModifiedSinceSave(false);
    for (auto entry : {letters, words}) {
        for (auto bad : {"1 pt +", "3 / 0", "2 em", "70%", "2 ptx", "-1000.1", "1000 + 1"}) {
            SCOPED_TRACE(bad);
            enter_spacing(entry, bad);
            EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(entry)), bad);
            EXPECT_EQ(desktop->messageStack()->currentMessageType(), WARNING_MESSAGE);
            enter_spacing(entry, bad, true);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        }
    }
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    for (auto entry : {letters, words}) {
        select();
        bool const letter = entry == letters;
        enter_spacing(entry, letter ? "-3 pt : 2" : "1/8 in + 3 pt", !letter);
        doc->ensureUpToDate();
        EXPECT_EQ(sp_te_get_string_multiline(item), "AB CDE");
        for (int index = 0; index < 6; ++index) {
            SCOPED_TRACE(index);
            auto style = sp_te_style_at_position(item, te_get_layout(item)->charIndexToIterator(index));
            ASSERT_TRUE(style);
            auto const check = [&](SPILengthOrNormal const &spacing) {
                if (index == 0 || index == 5) {
                    EXPECT_TRUE(spacing.normal);
                } else {
                    EXPECT_EQ(spacing.unit, SP_CSS_UNIT_PX);
                    EXPECT_NEAR(spacing.computed, letter ? -2 : 16, 1e-6);
                }
            };
            if (letter) check(style->letter_spacing);
            else check(style->word_spacing);
        }
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
}

TEST_F(TypeSelectionCues, TextSpacingCalculationsKeepTheLineHeightUnit)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    prefs->setInt("/tools/text/lineheight/display_unit", SP_CSS_UNIT_PT);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='260' height='200'>"
        "<text id='lines' x='10' y='20' style='line-height:1.25'>Lines</text>"
        "<text id='percent' x='10' y='50' style='line-height:125%'>Percent</text>"
        "<text id='em' x='10' y='80' style='line-height:1.25em'>Em</text>"
        "<text id='ex' x='10' y='110' style='line-height:2.5ex'>Ex</text>"
        "<text id='length' x='10' y='140' style='line-height:20px'>Length</text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    UI::Toolbar::TextToolbar toolbar;
    auto entry = spacing_entry(GTK_WIDGET(toolbar.gobj()), "_line_height_item");
    ASSERT_TRUE(entry);
    struct Example { char const *id, *bad, *good; int unit; double expected; };
    for (auto const &example : {
             Example{"lines", "1 mm", "3 lines / 2", SP_CSS_UNIT_NONE, 1.5},
             Example{"percent", "1 em", "100% + 5^2 * 2", SP_CSS_UNIT_PERCENT, 1.5},
             Example{"em", "1 pt", "3 em / 2", SP_CSS_UNIT_EM, 1.5},
             Example{"ex", "100%", "2 ex + 1", SP_CSS_UNIT_EX, 3.},
             // A bare 3 here is three displayed points. Store the resulting length in px.
             Example{"length", "3 lines", "1/4 in + 3", SP_CSS_UNIT_PX, 28.}}) {
        SCOPED_TRACE(example.id);
        auto item = cast<SPItem>(doc->getObjectById(example.id));
        ASSERT_TRUE(item);
        desktop->getSelection()->set(item);
        desktop->setTool("/tools/text");
        auto tool = SP_TEXT_CONTEXT(desktop->getTool());
        ASSERT_TRUE(tool && tool->textItem() == item);
        toolbar.setDesktop(desktop.get());
        auto cleanup = scope_exit([&] { toolbar.setDesktop(nullptr); desktop->setTool("/tools/select"); });
        tool->placeCursor(item, te_get_layout(item)->begin());
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::clearUndo(doc.get());
        for (auto bad : {example.bad, "1 - 2", "4 *", "2^", "10001"}) {
            SCOPED_TRACE(bad);
            enter_spacing(entry, bad);
            EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(entry)), bad);
            EXPECT_EQ(desktop->messageStack()->currentMessageType(), WARNING_MESSAGE);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        }
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        enter_spacing(entry, example.good);
        doc->ensureUpToDate();
        EXPECT_EQ(item->style->line_height.unit, example.unit);
        EXPECT_NEAR(item->style->line_height.value, example.expected, 1e-6);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
}

TEST_F(TypeSelectionCues, TextSpacingCalculationsForShiftsAndRotation)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='180'>"
        "<g transform='matrix(2 0 0 3 8 9)'>"
        "<text id='type' x='10' y='30' font-size='16' dx='0 1 0 0 0' dy='0 -2 0 0 0' "
        "rotate='0 10 20 30 0'>ABCDE</text></g></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("type"));
    ASSERT_TRUE(item);
    activate();
    desktop->getSelection()->set(item);
    desktop->setTool("/tools/text");
    auto tool = SP_TEXT_CONTEXT(desktop->getTool());
    ASSERT_TRUE(tool && tool->textItem() == item);
    UI::Toolbar::TextToolbar toolbar;
    toolbar.setDesktop(desktop.get());
    auto cleanup = scope_exit([&] { toolbar.setDesktop(nullptr); desktop->setTool("/tools/select"); });
    auto dx = spacing_entry(GTK_WIDGET(toolbar.gobj()), "_dx_item");
    auto dy = spacing_entry(GTK_WIDGET(toolbar.gobj()), "_dy_item");
    auto rotate = spacing_entry(GTK_WIDGET(toolbar.gobj()), "_rotation_item");
    ASSERT_TRUE(dx && dy && rotate);
    auto select = [&] {
        auto layout = te_get_layout(item);
        tool->text_sel_start = layout->charIndexToIterator(4);
        tool->text_sel_end = layout->charIndexToIterator(1);
        desktop->emit_text_cursor_moved(tool);
    };
    select();
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    auto const transform = item->i2doc_affine();
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    doc->setModifiedSinceSave(false);
    for (auto const &[entry, bad] : {std::pair{dx, "1 mm +"}, {dx, "-1001"}, {dx, "2 em"}, {dy, "12%"},
                                    {dy, "2/0"}, {dy, "1000 + .01"}, {rotate, "2 px"}, {rotate, "180° + 1"},
                                    {rotate, "-181 deg"}, {rotate, "90degx"}, {rotate, "90° /"}}) {
        SCOPED_TRACE(bad);
        enter_spacing(entry, bad);
        EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(entry)), bad);
        EXPECT_EQ(desktop->messageStack()->currentMessageType(), WARNING_MESSAGE);
        enter_spacing(entry, bad, true);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    }
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    struct Edit { GtkWidget *entry; char const *input; double x, y, angle; };
    for (auto const &edit : {Edit{dx, "-3 pt : 2", -2, -2, 10}, Edit{dy, "1/8 in", 1, 12, 10},
                             Edit{rotate, "-90° / 2", 1, -2, 315}, Edit{rotate, "45deg + 5^2", 1, -2, 70},
                             Edit{rotate, "0.25 turn", 1, -2, 90}, Edit{rotate, "100 grad", 1, -2, 90},
                             Edit{rotate, "1.5707963267948966 rad", 1, -2, 90}}) {
        SCOPED_TRACE(edit.input);
        select();
        enter_spacing(edit.entry, edit.input, edit.entry == dy);
        doc->ensureUpToDate();
        EXPECT_EQ(sp_te_get_string_multiline(item), "ABCDE");
        EXPECT_EQ(item->i2doc_affine(), transform);
        unsigned index = 0;
        auto attributes = text_tag_attributes_at_position(item, te_get_layout(item)->charIndexToIterator(1), &index);
        ASSERT_TRUE(attributes);
        ASSERT_EQ(index, 1u);
        // The text's transform acts on the local values at display time.
        // The opposite shift after D keeps E in its original position.
        EXPECT_NEAR(attributes->getDx(1), edit.x, 1e-6);
        EXPECT_NEAR(attributes->getDy(1), edit.y, 1e-6);
        EXPECT_NEAR(attributes->getDx(4), 1 - edit.x, 1e-6);
        EXPECT_NEAR(attributes->getDy(4), -2 - edit.y, 1e-6);
        EXPECT_DOUBLE_EQ(attributes->getRotate(0), 0);
        for (unsigned i = 1; i <= 3; ++i) {
            EXPECT_NEAR(attributes->getRotate(i), edit.angle + 10 * (i - 1), 1e-5);
        }
        EXPECT_DOUBLE_EQ(attributes->getRotate(4), 0);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
}

TEST_F(TypeSelectionCues, FillKeepsAnchorsSelectedButOnlyChosenAnchorsShowBezierHandles)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    constexpr auto handles = "/tools/nodes/show_handles";
    prefs->setBool(handles, true);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<g transform='translate(10 10)'><path id='oval' stroke='black' stroke-width='6' "
        "d='M40 90 C40 50 80 30 140 30 C200 30 240 50 240 90 "
        "C240 130 200 150 140 150 C80 150 40 130 40 90 Z'/></g></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto *tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto &points = *tool->_selected_nodes;
    auto check = [&](unsigned count, bool show) {
        EXPECT_EQ(points.size(), count);
        ASSERT_EQ(points.allPoints().size(), 4u);
        for (auto point : points.allPoints()) {
            auto node = dynamic_cast<UI::Node *>(point);
            ASSERT_TRUE(node);
            EXPECT_EQ(node->front()->visible(), show && node->selected());
            EXPECT_EQ(node->back()->visible(), show && node->selected());
        }
    };

    Geom::Point const fill(150, 100), top(150, 40), right(250, 100);
    dragPointer(fill, fill);
    ASSERT_EQ(desktop->getSelection()->single(), doc->getObjectById("oval"));
    check(4, false);
    prefs->setBool(handles, false);
    prefs->setBool(handles, true);
    check(4, false);
    SelectionHelper::selectAll(desktop.get()); // Ctrl+A selects the active subpaths.
    check(4, true);
    dragPointer(fill, fill);
    check(4, false);
    points.selectAll(); // Select all anchors across all paths.
    check(4, true);
    dragPointer(top, top);
    check(1, true);
    dragPointer(right, right, GDK_SHIFT_MASK);
    check(2, true);
    prefs->setBool(handles, false);
    check(2, false);
    prefs->setBool(handles, true);
    check(2, true);
    dragPointer(right, right, GDK_SHIFT_MASK);
    check(1, true);
    dragPointer(fill, fill);
    check(4, false);

    // Rebuilding the same path restores a segment and its endpoints. Its
    // second point must not reveal handles merely because it was added first.
    auto at = [&](Geom::Point p) -> UI::Node * {
        for (auto point : points.allPoints()) {
            if (Geom::are_near(point->position(), desktop->doc2dt(p))) return dynamic_cast<UI::Node *>(point);
        }
        return nullptr;
    };
    ASSERT_TRUE(at(top) && at(right));
    points.selectSegment(at(top), at(right), true);
    ASSERT_TRUE(points.segmentSelected(at(top), at(right)));
    doc->getObjectById("oval")->setAttribute("d",
        "M40 90 C40 50 80 30 140 30 C200 30 240 55 240 90 C240 130 200 150 140 150 C80 150 40 130 40 90 Z");
    doc->ensureUpToDate();
    ASSERT_TRUE(at(top) && at(right));
    EXPECT_TRUE(points.segmentSelected(at(top), at(right)));
    check(4, false);
}

TEST_F(TypeSelectionCues, MissingGlyphCueTracksTypingUndoAndPreference)
{
    auto restore = Preferences::get()->temporaryPreferences();
    using namespace Inkscape::Display;
    Preferences::get()->setBool(FontHighlight::PREFERENCE, true);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<text id='label' x='24' y='100' font-family='Arial' font-size='26'>AXB</text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto *label = cast<SPItem>(doc->getObjectById("label"));
    ASSERT_TRUE(label);
    ASSERT_TRUE(font_highlight_shape(label).empty());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const *layout = te_get_layout(label);
    ASSERT_TRUE(layout);
    // A supplementary-plane private-use character absent from the text font.
    sp_te_replace(label, layout->charIndexToIterator(1), layout->charIndexToIterator(2), "\xf4\x8f\xbf\xbd");
    DocumentUndo::done(doc.get(), RC_("Undo", "Type a character"), "");
    doc->ensureUpToDate();
    auto const saved = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_EQ(saved.find("glyphs-missing"), std::string::npos);
    layout = te_get_layout(label);
    auto const expected = layout->createSelectionShape(layout->charIndexToIterator(1), layout->charIndexToIterator(2),
                                                        Geom::identity());
    ASSERT_EQ(expected.size(), 4u);
    EXPECT_EQ(font_highlight_shape(label), expected);
    auto const center = ((expected[0] + expected[2]) / 2.) * label->i2dt_affine();
    ASSERT_TRUE(Geom::Rect(0, 0, width - 1, height - 1).contains(center));
    auto tinted = [&] {
        auto image = render(*desktop->getCanvasSketch());
        auto const value = pixel(*image, int(center.x()), int(center.y()));
        return (value >> 24) && ((value >> 16) & 255) > ((value >> 8) & 255);
    };
    EXPECT_TRUE(tinted());
    Preferences::get()->setBool(FontHighlight::PREFERENCE, false);
    EXPECT_FALSE(tinted());
    Preferences::get()->setBool(FontHighlight::PREFERENCE, true);
    EXPECT_TRUE(tinted());
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), saved);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_TRUE(font_highlight_shape(label).empty());
    EXPECT_FALSE(tinted());
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(font_highlight_shape(label), expected);
    EXPECT_TRUE(tinted());
}

TEST_F(TypeSelectionCues, FallbackGlyphFollowsTheChosenFont)
{
    using namespace Inkscape::Display;
    // Arial does not contain the snowman. Segoe UI Symbol does.
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<text id='label' x='24' y='100' font-family='Arial' font-size='26'>A&#x2603;B</text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto *label = cast<SPItem>(doc->getObjectById("label"));
    ASSERT_TRUE(label);
    auto const *layout = te_get_layout(label);
    ASSERT_TRUE(layout);
    auto const expected = layout->createSelectionShape(layout->charIndexToIterator(1), layout->charIndexToIterator(2),
                                                        Geom::identity());
    ASSERT_EQ(expected.size(), 4u);
    EXPECT_EQ(font_highlight_shape(label), expected);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    label->getRepr()->setAttribute("font-family", "Segoe UI Symbol");
    DocumentUndo::done(doc.get(), RC_("Undo", "Choose a font"), "");
    doc->ensureUpToDate();
    EXPECT_TRUE(font_highlight_shape(label).empty());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(font_highlight_shape(label), expected);
    label->getRepr()->setAttribute("font-family", "Arial, Segoe UI Symbol");
    doc->ensureUpToDate();
    EXPECT_TRUE(font_highlight_shape(label).empty());
}

TEST_F(TypeSelectionCues, GlyphCuesIgnoreStaleHintsAndInvisibleCharacters)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' width='320' height='200'>"
        "<text id='label' x='24' y='100' font-family='Arial' proof:glyphs-missing='true'>"
        "office e&#x301; &#x200B; A&#xFE0F; <tspan opacity='0'>&#x10FFFD;</tspan>"
        "<tspan visibility='hidden'>&#x10FFFD;</tspan></text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto *label = cast<SPItem>(doc->getObjectById("label"));
    ASSERT_TRUE(label);
    auto const saved = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_TRUE(Inkscape::Display::font_highlight_shape(label).empty());
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), saved);
}

TEST_F(TypeSelectionCues, PureCyanOneDevicePixelAndDeselect)
{
    auto restore = Preferences::get()->temporaryPreferences();
    activate();
    auto selection = desktop->getSelection();
    selection->set(doc->getObjectById("point"));
    for (int scale : {1, 2}) {
        auto const image = render(*controls, scale);
        for (auto y : {40., 70.}) {
            auto const p = desktop->doc2dt({35, y});
            EXPECT_FALSE(controls->pick_item(p));
            auto const x = int(p.x() * scale), row = int(p.y() * scale);
            EXPECT_EQ(pixel(*image, x, row), cyan);
            EXPECT_EQ(pixel(*image, x, row - 1), 0u);
            EXPECT_EQ(pixel(*image, x, row + 1), 0u);
        }
    }
    selection->set(doc->getObjectById("vertical"));
    for (int scale : {1, 2}) {
        auto const image = render(*controls, scale);
        auto const p = desktop->doc2dt({100, 35});
        auto const x = int(p.x() * scale), row = int(p.y() * scale);
        EXPECT_EQ(pixel(*image, x, row), cyan);
        EXPECT_EQ(pixel(*image, x - 1, row), 0u);
        EXPECT_EQ(pixel(*image, x + 1, row), 0u);
    }
    selection->set(doc->getObjectById("shear"));
    auto const image = render(*controls, 2);
    auto const p = desktop->doc2dt({40, 61}); // (32,40) after the shear and translation
    auto const x = int(p.x() * 2), row = int(p.y() * 2);
    auto const colour = pixel(*image, x, row) | pixel(*image, x, row - 1);
    EXPECT_NE(colour, 0u);
    EXPECT_EQ(colour & 0x00ff0000u, 0u);
    EXPECT_EQ(pixel(*image, x, row + 3), 0u);
    EXPECT_EQ(pixel(*image, x, row - 3), 0u);
    selection->clear();
    auto const cleared = render(*controls, 2);
    EXPECT_EQ(pixel(*cleared, x, row) | pixel(*cleared, x, row - 1), 0u);
}

TEST_F(TypeSelectionCues, LiveCornerDragPreviewsBothEndsAndEscapeRestoresThePath)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<path id='shape' d='M40 40H240V160H40Z'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto path = doc->getObjectById("shape");
    ASSERT_TRUE(path);
    desktop->getSelection()->set(path);
    auto flush = [] {
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
    };
    flush();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 4u);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto original = sp_repr_save_buf(doc->getReprDoc());
    auto const centre = desktop->doc2dt({40, 40}) +
                        21. * Geom::unit_vector(desktop->doc2dt({41, 41}) - desktop->doc2dt({40, 40})) /
                        desktop->current_zoom();
    auto at = [&](Cairo::ImageSurface &image, Geom::Point point) {
        auto p = desktop->doc2dt(point);
        return pixel(image, int(std::round(p.x())), int(std::round(p.y())));
    };
    for (bool cancel : {true, false}) {
        flush();
        auto initial = render(*controls);
        auto widget = controls->pick_item(centre);
        ASSERT_TRUE(widget);
        ASSERT_EQ(widget->get_name(), "CanvasItemCtrl:LiveCorner");
        ButtonPressEvent press;
        press.button = 1;
        press.num_press = 1;
        press.pos = desktop->d2w(centre);
        ASSERT_TRUE(widget->handle_event(press));
        MotionEvent drag;
        drag.modifiers = GDK_BUTTON1_MASK;
        // All four corners share a 120 px side. Asking for 90 px shows
        // the actual limit as text as well as colouring the curves.
        drag.pos = desktop->d2w(centre + desktop->doc2dt({45, 45}) - desktop->doc2dt({0, 0}));
        EXPECT_TRUE(widget->handle_event(drag));
        EXPECT_STREQ(desktop->messageStack()->currentMessage(), "Radius limited to 60.00 px");
        for (double radius : {16., 40.}) {
            drag.pos = desktop->d2w(centre + desktop->doc2dt({radius / 2, radius / 2}) - desktop->doc2dt({0, 0}));
            EXPECT_TRUE(widget->handle_event(drag));
            if (radius == 16.) EXPECT_STREQ(desktop->messageStack()->currentMessage(), "Corner radius: 16.00 px");
            auto image = render(*controls);
            for (auto point : {Geom::Point(40 + radius, 40), Geom::Point(40, 40 + radius)}) {
                EXPECT_NE(at(*initial, point), cyan);
                EXPECT_EQ(at(*image, point), cyan);
                auto hit = controls->pick_item(desktop->doc2dt(point));
                if (hit) EXPECT_NE(hit->get_name(), "CanvasItemCtrl:LiveCornerAnchor");
            }
            if (radius == 40.) EXPECT_NE(at(*image, {56, 40}), cyan);
            EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 4u);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        }
        if (cancel) {
            GdkKeymapKey *keys = nullptr;
            int count = 0;
            ASSERT_TRUE(gdk_display_map_keyval(gdk_display_get_default(), GDK_KEY_Escape, &keys, &count));
            auto free_keys = scope_exit([&] { g_free(keys); });
            ASSERT_GT(count, 0);
            KeyPressEvent escape;
            escape.keyval = GDK_KEY_Escape;
            escape.keycode = keys[0].keycode;
            escape.group = keys[0].group;
            EXPECT_TRUE(widget->handle_event(escape));
            flush();
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
            EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        } else {
            ButtonReleaseEvent release;
            release.button = 1;
            release.modifiers = drag.modifiers;
            release.pos = drag.pos;
            EXPECT_TRUE(widget->handle_event(release));
            doc->ensureUpToDate();
            flush();
            ASSERT_TRUE(path->getAttribute("inkscape:live-corners"));
            EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 8u);
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
            doc->ensureUpToDate();
            flush();
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
            EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        }
        auto cleared = render(*controls);
        EXPECT_NE(at(*cleared, {80, 40}), cyan);
        EXPECT_NE(at(*cleared, {40, 80}), cyan);
    }
}

TEST_F(TypeSelectionCues, LiveRoundHandleDragCancelsOrCommitsItsLastSample)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/tools/nodes/show_handles", true);
    prefs->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
        "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape'>"
        "<path id='round' d='M20 20H160 C171.045695 20 180 28.954305 180 40 V120H20Z' "
        "inkscape:live-corners='1|M20 20H180V120H20Z|0,1,20,0,0;'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto path = cast<SPPath>(doc->getObjectById("round"));
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(path && tool);
    desktop->getSelection()->set(path);
    doc->getNamedView()->snap_manager.snapprefs.setSnapEnabledGlobally(false);
    UI::Node *anchor = nullptr;
    for (auto point : tool->_selected_nodes->allPoints()) {
        if (Geom::are_near(point->position(), desktop->doc2dt({160, 20}))) anchor = dynamic_cast<UI::Node *>(point);
    }
    ASSERT_TRUE(anchor);
    tool->_selected_nodes->insert(anchor);
    UI::ControlPoint *control = anchor->front();
    ASSERT_TRUE(control->visible());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    auto const start = control->position();
    auto midpoint = [&] { return (*path->curveForEdit())[0][1].pointAt(.5); };
    auto const before = midpoint();
    for (bool cancel : {true, false}) {
        ButtonPressEvent press;
        press.button = 1;
        press.pos = desktop->d2w(start);
        ASSERT_TRUE(control->_eventHandler(tool, press));
        MotionEvent motion;
        motion.modifiers = GDK_BUTTON1_MASK;
        motion.pos = desktop->d2w(desktop->doc2dt({171.045695, 28}));
        ASSERT_TRUE(control->_eventHandler(tool, motion));
        if (cancel) {
            GdkKeymapKey *keys = nullptr;
            int count = 0;
            ASSERT_TRUE(gdk_display_map_keyval(gdk_display_get_default(), GDK_KEY_Escape, &keys, &count));
            auto free_keys = scope_exit([&] { g_free(keys); });
            ASSERT_GT(count, 0);
            KeyPressEvent escape;
            escape.keyval = GDK_KEY_Escape;
            escape.keycode = keys[0].keycode;
            escape.group = keys[0].group;
            ASSERT_TRUE(control->_eventHandler(tool, escape));
            EXPECT_EQ(control->position(), start);
            EXPECT_EQ(anchor->type(), UI::NODE_SMOOTH);
        } else {
            ButtonReleaseEvent release;
            release.button = 1;
            release.modifiers = motion.modifiers;
            release.pos = motion.pos;
            ASSERT_TRUE(control->_eventHandler(tool, release));
            doc->ensureUpToDate();
            EXPECT_NEAR(midpoint().y() - before.y(), 3, 1e-5); // 3/8 of the handle's 8 px move.
            EXPECT_FALSE(path->getAttribute(UI::LiveCorners::attribute));
            auto const first_change = midpoint();
            auto const once = sp_repr_save_buf(doc->getReprDoc());
            // The first move makes ordinary geometry. The opposite end must
            // stay independently editable after there is no live record.
            UI::Node *second = nullptr;
            for (auto point : tool->_selected_nodes->allPoints()) {
                if (Geom::are_near(point->position(), desktop->doc2dt({180, 40}))) {
                    second = dynamic_cast<UI::Node *>(point);
                }
            }
            ASSERT_TRUE(second);
            tool->_selected_nodes->clear();
            tool->_selected_nodes->insert(second);
            UI::ControlPoint *next = second->back();
            ASSERT_TRUE(next->visible());
            auto const other_end = next->position();
            press.pos = desktop->d2w(other_end);
            motion.pos = desktop->d2w(other_end + Geom::Point(8, 0));
            ASSERT_TRUE(next->_eventHandler(tool, press));
            EXPECT_TRUE(next->_eventHandler(tool, motion));
            GdkKeymapKey *keys = nullptr;
            int count = 0;
            ASSERT_TRUE(gdk_display_map_keyval(gdk_display_get_default(), GDK_KEY_Escape, &keys, &count));
            auto free_keys = scope_exit([&] { g_free(keys); });
            ASSERT_GT(count, 0);
            KeyPressEvent escape;
            escape.keyval = GDK_KEY_Escape;
            escape.keycode = keys[0].keycode;
            escape.group = keys[0].group;
            ASSERT_TRUE(next->_eventHandler(tool, escape));
            doc->ensureUpToDate();
            EXPECT_EQ(next->position(), other_end);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), once);
            ASSERT_TRUE(next->_eventHandler(tool, press));
            EXPECT_TRUE(next->_eventHandler(tool, motion));
            release.pos = motion.pos;
            EXPECT_TRUE(next->_eventHandler(tool, release));
            doc->ensureUpToDate();
            EXPECT_NEAR(midpoint().x() - first_change.x(), 3, 1e-5);
            EXPECT_NEAR(midpoint().y(), first_change.y(), 1e-5);
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
            doc->ensureUpToDate();
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), once);
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        }
        doc->ensureUpToDate();
        EXPECT_LT(Geom::distance(midpoint(), before), 1e-5);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
}

TEST_F(TypeSelectionCues, DetachedRoundSecondHandleRetractsInSvgAndUndo)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/tools/nodes/show_handles", true);
    prefs->setInt("/options/dragtolerance/value", 2);
    prefs->setInt("/options/svgoutput/numericprecision", 10);
    // Two live rounds sharing the full available side, including its tiny straight remnant.
    auto model = UI::LiveCorners::Model::read("1|M20 20H180V120H20Z|0,1,49.99995,0,0;0,2,49.99995,0,0;");
    ASSERT_TRUE(model);
    auto const outline = model->render();
    auto const svg = "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
                     "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape'>"
                     "<path id='cap' transform='translate(10 8) scale(1.5 1.25)' d='" +
                     sp_svg_write_path(outline) + "' inkscape:live-corners='" + model->write() + "'/></svg>";
    doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto path = cast<SPPath>(doc->getObjectById("cap"));
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(path && tool);
    desktop->getSelection()->set(path);
    doc->getNamedView()->snap_manager.snapprefs.setSnapEnabledGlobally(false);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto &points = *tool->_selected_nodes;
    auto const transform = path->i2dt_affine();
    auto find = [&](Geom::Point local) -> UI::Node * {
        for (auto point : points.allPoints()) {
            if (Geom::are_near(point->position(), local * transform, 1e-5)) return dynamic_cast<UI::Node *>(point);
        }
        return nullptr;
    };
    auto first = find(outline[0][1].initialPoint());
    ASSERT_TRUE(first);
    first->front()->move(first->front()->position() + Geom::Point(0, 8));
    points.signal_commit.emit(UI::COMMIT_MOUSE_MOVE);
    doc->ensureUpToDate();
    auto const once = sp_repr_save_buf(doc->getReprDoc());

    auto last = find(outline[0][1].finalPoint());
    ASSERT_TRUE(last);
    ASSERT_EQ(last->type(), UI::NODE_CUSP);
    points.insert(last);
    UI::ControlPoint *control = last->back();
    ASSERT_TRUE(control->visible());
    // At t = 1/2 the last control contributes 3/8 of its displacement to the cubic.
    auto const before = (*path->curveForEdit())[0][1].pointAt(.5) * transform;
    auto const expected = before + (last->position() - control->position()) * .375;
    ButtonPressEvent press;
    press.button = 1;
    press.pos = desktop->d2w(control->position());
    ASSERT_TRUE(control->_eventHandler(tool, press));
    MotionEvent motion;
    motion.modifiers = GDK_BUTTON1_MASK;
    motion.pos = desktop->d2w(last->position()) + Geom::Point(1, 0); // Within tolerance, off the anchor.
    ASSERT_TRUE(control->_eventHandler(tool, motion));
    ButtonReleaseEvent release;
    release.button = 1;
    release.modifiers = motion.modifiers;
    release.pos = motion.pos;
    ASSERT_TRUE(control->_eventHandler(tool, release));
    EXPECT_TRUE(last->back()->isDegenerate());
    doc->ensureUpToDate();
    EXPECT_LT(Geom::distance((*path->curveForEdit())[0][1].pointAt(.5) * transform, expected), 1e-5);

    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    reopened->ensureUpToDate();
    auto saved = cast<SPPath>(reopened->getObjectById("cap"));
    ASSERT_TRUE(saved && saved->curveForEdit());
    EXPECT_LT(Geom::distance((*saved->curveForEdit())[0][1].pointAt(.5) * transform, expected), 1e-5);
    auto remaining = UI::LiveCorners::Model::read(saved->getAttribute(UI::LiveCorners::attribute));
    ASSERT_TRUE(remaining && remaining->hasRounding());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), once);
}

TEST_F(TypeSelectionCues, DirectDragHidesBaselinesUntilReleaseOrCancel)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/dragtolerance/value", 4);
    activate();
    auto *nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    auto *selection = desktop->getSelection();
    auto *first = doc->getObjectById("first");
    ASSERT_TRUE(first && controls && desktop->getCanvasDrawing() && desktop->getCanvasDrawing()->get_drawing());
    auto check = [&](bool original, bool moved) {
        doc->ensureUpToDate();
        selection->emitModified(); // Exercise the redraw any document change could schedule.
        auto const image = render(*controls);
        auto const a = desktop->doc2dt({35., 120.});
        auto const b = desktop->doc2dt({115., 120.});
        EXPECT_EQ(pixel(*image, int(a.x()), int(a.y())) == cyan, original);
        EXPECT_EQ(pixel(*image, int(b.x()), int(b.y())) == cyan, moved);
    };
    enum class Finish { Escape, BackAtStart, Moved };
    for (auto finish : {Finish::Escape, Finish::BackAtStart, Finish::Moved}) {
        SCOPED_TRACE(static_cast<int>(finish));
        desktop->getCanvasDrawing()->get_drawing()->update();
        ButtonPressEvent press;
        press.button = 1;
        // Pick a painted part of the word without depending on the default font.
        bool picked = false;
        for (int y = 112; y < 120 && !picked; ++y) {
            for (int x = 21; x < 60 && !picked; ++x) {
                press.pos = Geom::Point(x, y);
                picked = desktop->getItemAtPoint(press.pos, true) == first;
            }
        }
        ASSERT_TRUE(picked);
        ASSERT_TRUE(nodes->root_handler(press));
        ASSERT_EQ(selection->single(), first);
        MotionEvent drag;
        drag.modifiers = GDK_BUTTON1_MASK | GDK_SHIFT_MASK;
        drag.pos = press.pos + Geom::Point(1, 0);
        ASSERT_TRUE(nodes->root_handler(drag));
        check(true, false); // Within the click tolerance.
        drag.pos = press.pos + Geom::Point(80, 0) * desktop->d2w().withoutTranslation();
        ASSERT_TRUE(nodes->root_handler(drag));
        check(false, false);
        if (finish == Finish::Escape) {
            GdkKeymapKey *keys = nullptr;
            int count = 0;
            ASSERT_TRUE(gdk_display_map_keyval(gdk_display_get_default(), GDK_KEY_Escape, &keys, &count));
            auto free_keys = scope_exit([&] { g_free(keys); });
            ASSERT_GT(count, 0);
            KeyPressEvent escape;
            escape.keyval = GDK_KEY_Escape;
            escape.keycode = keys[0].keycode;
            escape.group = keys[0].group;
            ASSERT_TRUE(nodes->root_handler(escape));
        } else {
            if (finish == Finish::BackAtStart) {
                drag.pos = press.pos;
                ASSERT_TRUE(nodes->root_handler(drag));
                check(false, false);
            }
            ButtonReleaseEvent release;
            release.button = 1;
            release.pos = drag.pos;
            release.modifiers = drag.modifiers;
            ASSERT_TRUE(nodes->root_handler(release));
        }
        check(finish != Finish::Moved, finish == Finish::Moved);
    }
}

void TypeSelectionCues::dragTransformedClip(bool grouped)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/grabsensitivity/value", 8);
    Preferences::get()->setInt("/options/dragtolerance/value", 0);
    Preferences::get()->setBool("/options/preservetransform/value", true);
    auto const shape = grouped ? "<g transform='translate(4 0)'><path d='M6 10 H36 V30 H6 Z'/></g>"
                               : "<path d='M10 10 H40 V30 H10 Z'/>";
    auto const svg = std::string(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs><clipPath id='clip' transform='matrix(0 2 -3 0 160 10)'>") + shape +
        "</clipPath></defs>"
        "<g id='owner' clip-path='url(#clip)' transform='translate(30 20)'>"
        "<rect width='170' height='130'/></g></svg>";
    doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    DocumentUndo::setUndoSensitive(doc.get(), true);
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    auto owner = cast<SPItem>(doc->getObjectById("owner"));
    ASSERT_TRUE(nodes && owner);
    auto const original = owner->i2dt_affine();
    auto &snap = doc->getNamedView()->snap_manager.snapprefs;
    auto reset = scope_exit([&snap, saved = snap] { snap = saved; });
    snap.setSnapEnabledGlobally(false);

    auto check = [&](Geom::Point first) {
        doc->ensureUpToDate();
        EXPECT_TRUE(owner->i2dt_affine() == original);
        auto const outlines = clip_outlines(*owner);
        ASSERT_EQ(outlines.size(), 1u);
        ASSERT_FALSE(outlines.front().path.empty());
        auto const expected = desktop->doc2dt(first);
        EXPECT_LT(Geom::distance(outlines.front().path.front().initialPoint(), expected), 1e-6);
        ASSERT_EQ(nodes->_selected_nodes->size(), 1u);
        EXPECT_LT(Geom::distance((*nodes->_selected_nodes->begin())->position(), expected), 1e-6);
    };
    auto drag = [&](Geom::Point from, Geom::Point to, Geom::Point first) {
        desktop->getCanvasDrawing()->get_drawing()->update();
        ButtonPressEvent press;
        press.button = 1;
        press.pos = desktop->d2w(desktop->doc2dt(from));
        ASSERT_TRUE(nodes->root_handler(press));
        ASSERT_EQ(desktop->getSelection()->single(), owner);
        ASSERT_EQ(nodes->_selected_nodes->size(), 1u);
        MotionEvent move;
        move.modifiers = GDK_BUTTON1_MASK;
        move.pos = desktop->d2w(desktop->doc2dt(to));
        ASSERT_TRUE(nodes->root_handler(move));
        ButtonReleaseEvent release;
        release.button = 1;
        release.pos = move.pos;
        release.modifiers = move.modifiers;
        ASSERT_TRUE(nodes->root_handler(release));
        check(first);
    };
    // Moving just this corner inward leaves the other three corners defining the original box.
    ASSERT_NO_FATAL_FAILURE(drag({160, 50}, {148, 58}, {148, 58}));
    ASSERT_NO_FATAL_FAILURE(drag({130, 80}, {112, 90}, {130, 68}));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    ASSERT_NO_FATAL_FAILURE(check({148, 58}));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check({130, 68});
}

TEST_F(TypeSelectionCues, TransformedClipAnchorAndCentreMoveInDocumentUnits)
{
    dragTransformedClip(false);
}

TEST_F(TypeSelectionCues, TransformedClipGroupFollowsCentreUndo)
{
    dragTransformedClip(true);
}

TEST_F(TypeSelectionCues, DirectAnchorSnapHonoursSourceAndStationaryTargetKinds)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/options/snapindicator/value", false);
    Preferences::get()->setInt("/options/dragtolerance/value", 0);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
        "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd'>"
        "<path id='line' fill='none' stroke='black' stroke-width='8' stroke-linecap='round' "
        "sodipodi:nodetypes='czsssc' d='M30 40 C45 40 60 60 80 60 C100 60 130 80 160 80 "
        "H210 C230 80 235 120 260 120 H295'/>"
        "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    auto line = doc->getObjectById("line");
    ASSERT_TRUE(nodes && line);
    // SnapManager rejects targets outside the canvas. Allocate it without opening a window.
    gtk_widget_allocate(desktop->getCanvas()->gobj(), width, height, -1, nullptr);
    auto &snap = doc->getNamedView()->snap_manager.snapprefs;
    auto reset = scope_exit([&snap, saved = snap] { snap = saved; });
    snap.setObjectTolerance(8);
    snap.setSnapPostponedGlobally(false);
    snap.clearTargetMask(0);
    snap.setTargetMask(SNAPTARGET_NODE_CATEGORY);

    Geom::Point const symmetric(80, 60);
    auto drag = [&](Geom::Point start, Geom::Point to, Geom::Point expected, bool smooth, bool path) {
        SCOPED_TRACE(::testing::Message() << start << " to " << to);
        desktop->getSelection()->clear();
        desktop->getCanvasDrawing()->get_drawing()->update();
        snap.setSnapEnabledGlobally(true);
        snap.setTargetMask(SNAPTARGET_NODE_CUSP, !smooth);
        snap.setTargetMask(SNAPTARGET_NODE_SMOOTH, smooth);
        snap.setTargetMask(SNAPTARGET_PATH, path);
        ButtonPressEvent press;
        press.button = 1;
        press.pos = desktop->d2w(desktop->doc2dt(start));
        ASSERT_EQ(desktop->getItemAtPoint(press.pos, true), line);
        ASSERT_TRUE(nodes->root_handler(press));
        ASSERT_EQ(nodes->_selected_nodes->size(), 1u);
        auto anchor = dynamic_cast<UI::Node *>(*nodes->_selected_nodes->begin());
        ASSERT_TRUE(anchor);
        ASSERT_LT(Geom::distance(anchor->position(), desktop->doc2dt(start)), 1e-6);
        ASSERT_TRUE(desktop->get_display_area().contains(desktop->doc2dt(expected)));
        MotionEvent motion;
        motion.modifiers = GDK_BUTTON1_MASK;
        motion.pos = desktop->d2w(desktop->doc2dt(to));
        ASSERT_TRUE(nodes->root_handler(motion));
        EXPECT_LT(Geom::distance(anchor->position(), desktop->doc2dt(expected)), 1e-6);
        if (start == symmetric) {
            EXPECT_EQ(anchor->type(), UI::NODE_SYMMETRIC);
            EXPECT_NEAR(anchor->front()->length(), 20, 1e-6);
            EXPECT_LT(Geom::distance(anchor->front()->relativePos(), -anchor->back()->relativePos()), 1e-6);
        }

        // Return to the origin without committing geometry or picking a second snap.
        snap.setSnapEnabledGlobally(false);
        motion.pos = press.pos;
        ASSERT_TRUE(nodes->root_handler(motion));
        ButtonReleaseEvent release;
        release.button = 1;
        release.pos = press.pos;
        release.modifiers = motion.modifiers;
        ASSERT_TRUE(nodes->root_handler(release));
    };
    // A stationary smooth node is not a target in corner-only mode.
    ASSERT_NO_FATAL_FAILURE(drag({30, 40}, {163, 82}, {163, 82}, false, false));
    // But the segment between two stationary smooth nodes still is a path.
    ASSERT_NO_FATAL_FAILURE(drag({30, 40}, {185, 83}, {185, 80}, false, true));
    // The first press on an unselected smooth anchor must work in smooth-only mode.
    ASSERT_NO_FATAL_FAILURE(drag({160, 80}, {263, 122}, {260, 120}, true, false));
    // A symmetric anchor is a smooth target, and also a smooth source when grabbed.
    ASSERT_NO_FATAL_FAILURE(drag({30, 40}, {83, 62}, {83, 62}, false, false));
    ASSERT_NO_FATAL_FAILURE(drag({260, 120}, {83, 62}, symmetric, true, false));
    ASSERT_NO_FATAL_FAILURE(drag(symmetric, {263, 122}, {260, 120}, true, false));
}

TEST_F(TypeSelectionCues, PickingUsesReplacementDocumentBeforeAnyEdit)
{
    // A plain SVG has no current layer change to invalidate the cached item lists.
    constexpr std::string_view svg =
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<rect id='art' x='30' y='30' width='100' height='80'/></svg>";
    auto first = SPDocument::createNewDocFromMem(svg);
    auto next = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(first && next);
    SPDesktop view(first->getNamedView());
    INKSCAPE.add_desktop(&view);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&view); });

    auto check = [&](SPDocument &drawing) {
        auto item = drawing.getObjectById("art");
        ASSERT_TRUE(item);
        view.getCanvasDrawing()->get_drawing()->update();
        auto const point = view.d2w(view.doc2dt({70, 60}));
        EXPECT_EQ(view.getItemAtPoint(point, true), item);
        EXPECT_EQ(view.getItemAtPoint(point, false), item);
    };
    ASSERT_NO_FATAL_FAILURE(check(*first));
    view.setDocument(next.get());
    ASSERT_NO_FATAL_FAILURE(check(*next));
}

TEST_F(TypeSelectionCues, ClipOutlineRespectsForegroundArtwork)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/grabsensitivity/value", 8);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
        "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd'>"
        "<defs>"
        "<clipPath id='a'><path d='M50 45 H145 V140 H50 Z'/></clipPath>"
        "<clipPath id='b'><path d='M55 45 H170 V130 H55 Z'/></clipPath>"
        "<clipPath id='c'><path d='M200 45 H290 V140 H200 Z'/></clipPath>"
        "</defs>"
        "<rect id='base' width='320' height='200'/>"
        "<g id='lower' clip-path='url(#a)'><rect width='160' height='155'/></g>"
        "<g><rect id='cover' x='20' y='20' width='80' height='150'/></g>"
        "<g id='upper' clip-path='url(#b)'><rect x='130' y='75' width='30' height='30'/></g>"
        "<g id='outer' clip-path='url(#c)'><g><rect id='child' x='185' y='30' width='120' height='120'/></g></g>"
        "<rect sodipodi:insensitive='1' x='190' y='25' width='120' height='135'/>"
        "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    auto selection = desktop->getSelection();
    auto press_at = [&](Geom::Point at, char const *hit, char const *selected) {
        SCOPED_TRACE(::testing::Message() << at << " over " << hit);
        selection->clear();
        desktop->getCanvasDrawing()->get_drawing()->update();
        ButtonPressEvent press;
        press.button = 1;
        press.pos = desktop->d2w(desktop->doc2dt(at));
        ASSERT_EQ(desktop->getItemAtPoint(press.pos, true), doc->getObjectById(hit));
        ASSERT_TRUE(nodes->root_handler(press));
        EXPECT_EQ(selection->single(), doc->getObjectById(selected));
        ButtonReleaseEvent release;
        release.button = 1;
        release.pos = press.pos;
        release.modifiers = GDK_BUTTON1_MASK;
        ASSERT_TRUE(nodes->root_handler(release));
    };
    // The foreground covers the lower outline. Near both, the upper one is still reachable.
    ASSERT_NO_FATAL_FAILURE(press_at({50, 140}, "cover", "cover"));
    ASSERT_NO_FATAL_FAILURE(press_at({50, 45}, "cover", "upper"));
    // Neither background art nor the group's own content (under a locked object) covers the clip.
    ASSERT_NO_FATAL_FAILURE(press_at({170, 45}, "base", "upper"));
    ASSERT_NO_FATAL_FAILURE(press_at({203, 48}, "child", "outer"));
}

TEST_F(TypeSelectionCues, ClipHoverFollowsTheGrabAreaAndDocument)
{
    auto restore = Preferences::get()->temporaryPreferences();
    auto prefs = Preferences::get();
    prefs->setInt("/options/grabsensitivity/value", 8);
    prefs->setBool("/tools/nodes/pathflash_enabled", false);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs>"
        "<clipPath id='near'><path d='M100 30 H140 V110 H100 Z'/></clipPath>"
        "<clipPath id='far'><path d='M220 30 H260 V110 H220 Z'/></clipPath>"
        "</defs>"
        "<g id='owner' clip-path='url(#far)'><rect x='110' y='50' width='130' height='30'/></g>"
        "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    auto shows_near_outline = [&](double x) {
        desktop->getCanvasDrawing()->get_drawing()->update();
        MotionEvent motion;
        motion.pos = desktop->d2w(desktop->doc2dt({x, 70}));
        nodes->root_handler(motion);
        auto const image = render(*controls);
        int const y = int(desktop->doc2dt({100, 70}).y());
        return pixel(*image, 99, y) || pixel(*image, 100, y);
    };

    DocumentUndo::setUndoSensitive(doc.get(), true);
    auto owner = doc->getObjectById("owner");
    ASSERT_TRUE(owner);
    EXPECT_FALSE(shows_near_outline(100));
    owner->setAttribute("clip-path", "url(#near)");
    DocumentUndo::done(doc.get(), RC_("Undo", "Change clip"), "");
    doc->ensureUpToDate();
    EXPECT_TRUE(shows_near_outline(100));
    EXPECT_TRUE(shows_near_outline(101));

    // Widening the grab area can reach an owner outside the previous search region.
    EXPECT_FALSE(shows_near_outline(20));
    prefs->setInt("/options/grabsensitivity/value", 90);
    EXPECT_TRUE(shows_near_outline(20));
    prefs->setInt("/options/grabsensitivity/value", 8);

    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(shows_near_outline(100));
    owner = doc->getObjectById("owner");
    ASSERT_TRUE(owner);
    // Move into the empty region before the deferred modified notification.
    owner->setAttribute("transform", "translate(-120 0)");
    EXPECT_TRUE(shows_near_outline(100));
    doc->ensureUpToDate();
    EXPECT_TRUE(shows_near_outline(100));
    owner->deleteObject();
    doc->ensureUpToDate();
    EXPECT_FALSE(shows_near_outline(100));
}

static Gtk::Widget *objectsControl(Gtk::Widget &widget, char const *name)
{
    if (widget.get_name() == name) return &widget;
    for (auto child = widget.get_first_child(); child; child = child->get_next_sibling()) {
        if (auto hit = objectsControl(*child, name)) return hit;
    }
    return nullptr;
}

TEST_F(TypeSelectionCues, ObjectsPanelIsolatesOnlyTheSelectedContainer)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/dialogs/objects/layers_only", false);
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" width="320" height="200"
             xmlns:xlink="http://www.w3.org/1999/xlink">
          <rect width="320" height="200" fill="red"/>
          <g id="outer">
            <g id="group" style="opacity:.5;fill:blue">
              <rect id="child" width="35" height="20" style="mix-blend-mode:multiply"/>
            </g>
          </g>
          <g id="other" style="mix-blend-mode:screen">
            <rect x="45" width="35" height="30"/>
          </g>
          <use id="copy" xlink:href="#child" x="100" opacity=".5"/>
        </svg>)svg";
    doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto selection = desktop->getSelection();
    desktop->getCanvasDrawing()->get_drawing()->update();
    UI::Dialog::ObjectsPanel panel;
    panel.setDesktop(desktop.get());
    auto unbind = scope_exit([&] { panel.setDesktop(nullptr); });
    auto box = dynamic_cast<Gtk::CheckButton *>(objectsControl(panel, "IsolateBlending"));
    ASSERT_TRUE(box && !box->get_visible());
    EXPECT_FALSE(box->get_label().empty());
    auto sync = [&] {
        doc->ensureUpToDate();
        desktop->getCanvasDrawing()->get_drawing()->update();
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 120 && context->pending(); ++i) context->iteration(false);
    };
    auto item = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id)); };
    auto warned = [&](char const *id) {
        auto const report = Preflight::inspect(*doc);
        return std::ranges::any_of(report.findings, [&](auto const &f) {
            return f.rule == Preflight::Rule::GroupBlendIsolation && f.object == id;
        });
    };
    ASSERT_TRUE(item("group") && item("child") && item("other") && item("copy") && item("outer"));
    selection->set(item("child"));
    sync();
    EXPECT_FALSE(box->get_visible());
    selection->setList(std::vector{item("group"), item("other")});
    sync();
    EXPECT_FALSE(box->get_visible());
    selection->set(item("group"));
    sync();
    ASSERT_TRUE(box->get_visible() && box->get_sensitive());
    EXPECT_FALSE(box->get_active());
    EXPECT_TRUE(warned("group"));
    EXPECT_TRUE(warned("copy"));
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    box->set_active(true);
    sync();
    EXPECT_FALSE(warned("group"));
    EXPECT_TRUE(warned("copy"));
    EXPECT_EQ(item("group")->style->isolation.value, SP_CSS_ISOLATION_ISOLATE);
    EXPECT_NEAR(item("group")->style->opacity.as_double(), .5, 1e-6);
    EXPECT_EQ(item("child")->style->mix_blend_mode.value, SP_CSS_BLEND_MULTIPLY);
    EXPECT_FALSE(item("child")->style->isolation.set);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    sync();
    EXPECT_FALSE(box->get_active());
    EXPECT_TRUE(warned("group"));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    sync();
    EXPECT_TRUE(box->get_active());
    EXPECT_FALSE(warned("group"));
    item("outer")->setLocked(true);
    sync();
    EXPECT_FALSE(box->get_sensitive());
    item("outer")->setLocked(false);
    sync();
    EXPECT_TRUE(box->get_sensitive());
    box->set_active(false);
    sync();
    EXPECT_TRUE(warned("group"));

    selection->set(item("other"));
    sync();
    box->set_active(true);
    sync();
    auto other = item("other");
    EXPECT_EQ(other->style->mix_blend_mode.value, SP_CSS_BLEND_SCREEN);
    ASSERT_TRUE(set_blend_mode(other, SP_CSS_BLEND_DARKEN));
    DocumentUndo::done(doc.get(), RC_("Undo", "Change blend mode"), "");
    sync();
    EXPECT_EQ(other->style->mix_blend_mode.value, SP_CSS_BLEND_DARKEN);
    EXPECT_EQ(other->style->isolation.value, SP_CSS_ISOLATION_ISOLATE);
    box->set_active(false);
    sync();
    EXPECT_EQ(other->style->mix_blend_mode.value, SP_CSS_BLEND_DARKEN);
    EXPECT_EQ(other->style->isolation.value, SP_CSS_ISOLATION_AUTO);

    selection->set(item("copy"));
    sync();
    ASSERT_TRUE(box->get_visible() && box->get_sensitive());
    box->set_active(true);
    sync();
    EXPECT_FALSE(warned("copy"));
    EXPECT_TRUE(warned("group"));
    EXPECT_FALSE(item("child")->style->isolation.set);
    panel.setDesktop(nullptr);
    EXPECT_FALSE(box->get_visible());
}

TEST_F(TypeSelectionCues, ObjectsPanelEditsTheSelectedClipPlacement)
{
    using UI::Tools::NodeTool;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/dialogs/objects/layers_only", false);
    Preferences::get()->setBool("/dialogs/objects/expand_to_layer", false);
    Preferences::get()->setBool("/tools/nodes/edit_clipping_paths", false);
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" width="320" height="200"
             xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
          <defs>
            <clipPath id="clip"><path d="M10 10 H80 L45 70 Z"/></clipPath>
            <clipPath id="relative" clipPathUnits="objectBoundingBox"><path d="M0 0 H1 V1 Z"/></clipPath>
          </defs>
          <g id="parent">
            <g id="first" clip-path="url(#clip)"><path d="M0 0 H100 V80 H0Z"/></g>
            <g id="second" transform="translate(145 10)" clip-path="url(#clip)">
              <path id="art" d="M0 0 H100 V80 H0Z"/>
            </g>
          </g>
          <path id="box" d="M20 100 L40 135 L80 120 Z" clip-path="url(#relative)"/>
          <path id="plain" d="M30 150 H75"/>
        </svg>)svg";
    doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto selection = desktop->getSelection();
    auto nodes = dynamic_cast<NodeTool *>(desktop->getTool());
    ASSERT_TRUE(selection && nodes);
    desktop->getCanvasDrawing()->get_drawing()->update();
    UI::Dialog::ObjectsPanel panel;
    panel.setDesktop(desktop.get());
    auto unbind = scope_exit([&] { panel.setDesktop(nullptr); });
    auto section = objectsControl(panel, "ClipEditor");
    auto caption = dynamic_cast<Gtk::Label *>(objectsControl(panel, "ClipTarget"));
    auto outline = dynamic_cast<Gtk::Button *>(objectsControl(panel, "ClipOutline"));
    auto contents = dynamic_cast<Gtk::Button *>(objectsControl(panel, "ClipContents"));
    ASSERT_TRUE(section && caption && outline && contents);
    auto sync = [&] {
        doc->ensureUpToDate();
        desktop->getCanvasDrawing()->get_drawing()->update();
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 120 && context->pending(); ++i) context->iteration(false);
    };
    auto item = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id)); };
    auto first = item("first");
    auto second = item("second");
    auto parent = item("parent");
    auto art = item("art");
    ASSERT_TRUE(first && second && parent && art);
    ASSERT_FALSE(section->get_visible());
    selection->set(item("box"));
    sync();
    EXPECT_TRUE(section->get_visible());
    EXPECT_FALSE(outline->get_sensitive());
    EXPECT_FALSE(contents->get_sensitive());
    selection->setList(std::vector{first, second});
    sync();
    EXPECT_FALSE(section->get_visible());

    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    for (auto owner : {second, first}) {
        selection->set(owner);
        sync();
        ASSERT_TRUE(section->get_visible());
        ASSERT_TRUE(outline->get_sensitive() && contents->get_sensitive());
        EXPECT_EQ(caption->get_text(), _("Shared clipping path. Outline edits affect all uses."));
        g_signal_emit_by_name(outline->gobj(), "clicked");
        EXPECT_EQ(selection->singleItem(), owner);
        ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 3u);
        for (auto point : nodes->_selected_nodes->allPoints()) {
            EXPECT_EQ(point->position().x() > desktop->doc2dt({120, 0}).x(), owner == second);
        }
        g_signal_emit_by_name(contents->gobj(), "clicked");
        EXPECT_EQ(selection->singleItem(), owner);
        ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 4u);
        for (auto point : nodes->_selected_nodes->allPoints()) {
            EXPECT_EQ(point->position().x() > desktop->doc2dt({120, 0}).x(), owner == second);
        }
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    selection->set(second);
    art->setHidden(true);
    sync();
    EXPECT_TRUE(outline->get_sensitive());
    EXPECT_FALSE(contents->get_sensitive());
    art->setHidden(false);
    sync();
    EXPECT_TRUE(contents->get_sensitive());
    parent->setLocked(true);
    sync();
    EXPECT_FALSE(outline->get_sensitive());
    EXPECT_FALSE(contents->get_sensitive());
    parent->setLocked(false);
    sync();
    ASSERT_TRUE(outline->get_sensitive() && contents->get_sensitive());
    g_signal_emit_by_name(outline->gobj(), "clicked");
    ASSERT_EQ(selection->singleItem(), second);
    ClipActions::release(*selection, true);
    DocumentUndo::done(doc.get(), RC_("Undo", "Release clipping path"), "");
    sync();
    second = item("second");
    ASSERT_TRUE(second);
    EXPECT_FALSE(second->getClipObject());
    EXPECT_FALSE(section->get_visible());
    selection->set(first);
    sync();
    EXPECT_EQ(caption->get_text(), _("Clipping path"));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    sync();
    second = item("second");
    ASSERT_TRUE(second && second->getClipObject());
    selection->set(second);
    sync();
    EXPECT_TRUE(section->get_visible() && outline->get_sensitive());
    EXPECT_EQ(caption->get_text(), _("Shared clipping path. Outline edits affect all uses."));
    selection->set(item("plain"));
    sync();
    EXPECT_FALSE(section->get_visible());

    selection->set(second);
    sync();
    auto next = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(next);
    next->ensureUpToDate();
    desktop->setDocument(next.get());
    doc = std::move(next);
    sync();
    EXPECT_FALSE(section->get_visible());
    g_signal_emit_by_name(outline->gobj(), "clicked");
    EXPECT_TRUE(selection->isEmpty());
    EXPECT_TRUE(nodes->_selected_nodes->allPoints().empty());
    selection->set(item("first"));
    sync();
    ASSERT_TRUE(section->get_visible() && outline->get_sensitive());
    g_signal_emit_by_name(outline->gobj(), "clicked");
    EXPECT_EQ(selection->singleItem(), item("first"));
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 3u);
    panel.setDesktop(nullptr);
    EXPECT_FALSE(section->get_visible());
}

TEST_F(TypeSelectionCues, ClipCommandsSwitchControlsWithoutChangingArtwork)
{
    using UI::Tools::NodeTool;
    using Action = NodeTool::ClipAction;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/tools/nodes/edit_clipping_paths", true);
    Preferences::get()->setBool("/tools/nodes/edit_masks", true);
    doc = SPDocument::createNewDocFromMem(std::string_view(R"""(<svg xmlns="http://www.w3.org/2000/svg" width="320" height="200"
        xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
        <defs><clipPath id="clip"><path id="triangle" d="M10 10 H100 L50 90 Z"/></clipPath></defs>
        <g id="owner" transform="translate(30 12)" clip-path="url(#clip)">
          <g><path id="content" d="M0 0 H120 V100 H0 Z"/></g>
          <path display="none" d="M10 30 H65 V65 Z"/>
          <path sodipodi:insensitive="1" d="M20 40 H50 V60 Z"/>
        </g></svg>)"""));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    auto selection = desktop->getSelection();
    auto owner = cast<SPItem>(doc->getObjectById("owner"));
    ASSERT_TRUE(owner && owner->getClipObject());
    auto const clip = owner->getClipObject();
    auto const content = doc->getObjectById("content");
    auto const parent = content->parent;
    auto const modified = doc->isModifiedSinceSave();
    auto const anchor = [&](double x) {
        for (auto point : nodes->_selected_nodes->allPoints()) {
            if (Geom::are_near(point->position().x(), desktop->doc2dt({x, 0}).x(), 1e-6)) return true;
        }
        return false;
    };
    desktop->getCanvasDrawing()->get_drawing()->update();
    selection->set(owner);
    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(NodeTool::clipAction(desktop.get(), Action::EditMask));
        EXPECT_EQ(selection->single(), owner);
        EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 3u);
        EXPECT_TRUE(anchor(40)); // The mask starts 10 px into a group translated by 30 px.
        ASSERT_TRUE(NodeTool::clipAction(desktop.get(), Action::EditContents));
        EXPECT_EQ(selection->single(), owner);
        EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 4u);
        EXPECT_TRUE(anchor(30));
        EXPECT_EQ(desktop->messageStack()->currentMessageType(), WARNING_MESSAGE); // Hidden and locked content.
    }
    EXPECT_TRUE(nodes->edit_clipping_paths && nodes->edit_masks);
    EXPECT_TRUE(Preferences::get()->getBool("/tools/nodes/edit_clipping_paths"));
    EXPECT_TRUE(Preferences::get()->getBool("/tools/nodes/edit_masks"));
    EXPECT_EQ(owner->getClipObject(), clip);
    EXPECT_EQ(doc->getObjectById("triangle")->parent, clip);
    EXPECT_EQ(content->parent, parent);
    EXPECT_EQ(doc->isModifiedSinceSave(), modified);
    selection->clear();
    EXPECT_TRUE(nodes->_selected_nodes->allPoints().empty());
}

TEST_F(TypeSelectionCues, ClipCentrePressCannotCrossDocuments)
{
    using UI::Tools::NodeTool;
    using Action = NodeTool::ClipAction;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/dragtolerance/value", 0);
    Preferences::get()->setInt("/options/grabsensitivity/value", 8);
    Preferences::get()->setBool("/tools/nodes/edit_clipping_paths", false);
    constexpr std::string_view svg =
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs><clipPath id='clip'><g id='frame'><path d='M20 30 H100 V90 H20 Z'/></g></clipPath></defs>"
        "<g id='owner' clip-path='url(#clip)'><path d='M0 0 H130 L70 130 Z'/></g></svg>";
    auto first = SPDocument::createNewDocFromMem(svg);
    auto next = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(first && next);
    // Keep both drawings alive. Exercise a desktop rebind with the tool still installed.
    SPDesktop view(first->getNamedView());
    INKSCAPE.add_desktop(&view);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&view); });
    view.setTool("/tools/nodes");
    auto nodes = dynamic_cast<NodeTool *>(view.getTool());
    auto selection = view.getSelection();
    ASSERT_TRUE(nodes && selection);
    view.getCanvasDrawing()->get_drawing()->update();
    auto original = first->getObjectById("owner");
    ASSERT_TRUE(original);
    selection->set(original);
    ASSERT_TRUE(NodeTool::clipAction(&view, Action::EditMask));
    ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 4u);
    ButtonPressEvent press;
    press.button = 1;
    press.pos = view.d2w(view.doc2dt({60, 60}));
    ASSERT_TRUE(nodes->root_handler(press));
    ASSERT_FALSE(NodeTool::clipAction(&view, Action::EditContents));

    view.setDocument(next.get());
    ASSERT_EQ(view.getTool(), nodes);
    EXPECT_TRUE(selection->isEmpty());
    EXPECT_TRUE(nodes->_selected_nodes->allPoints().empty());
    view.getCanvasDrawing()->get_drawing()->update();
    auto replacement = next->getObjectById("owner");
    ASSERT_TRUE(replacement);
    selection->set(replacement);
    MotionEvent move;
    move.modifiers = GDK_BUTTON1_MASK;
    move.pos = view.d2w(view.doc2dt({220, 150}));
    nodes->root_handler(move);
    ButtonReleaseEvent release;
    release.button = 1;
    release.modifiers = move.modifiers;
    release.pos = move.pos;
    nodes->root_handler(release);
    EXPECT_EQ(selection->single(), replacement); // A late release over empty space is not a new click.
    for (auto drawing : {first.get(), next.get()}) {
        auto frame = drawing->getObjectById("frame");
        ASSERT_TRUE(frame);
        EXPECT_FALSE(frame->getAttribute("transform"));
    }

    ASSERT_TRUE(NodeTool::clipAction(&view, Action::EditContents));
    ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 3u);
    view.setDocument(next.get()); // Reattaching the same drawing keeps its selection and contents.
    ASSERT_EQ(view.getTool(), nodes);
    EXPECT_EQ(selection->single(), replacement);
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 3u);
    view.setDocument(first.get());
    ASSERT_EQ(view.getTool(), nodes);
    EXPECT_TRUE(selection->isEmpty());
    EXPECT_TRUE(nodes->_selected_nodes->allPoints().empty());
}

TEST_F(TypeSelectionCues, ClipCommandsRespectLayerSharedPathsAndInvalidSelection)
{
    using UI::Tools::NodeTool;
    using Action = NodeTool::ClipAction;
    auto restore = Preferences::get()->temporaryPreferences();
    doc = SPDocument::createNewDocFromMem(std::string_view(R"""(<svg xmlns="http://www.w3.org/2000/svg" width="320" height="200"
        xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
        xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">
        <defs>
          <clipPath id="a"><path d="M0 0 H80 V80 H0 Z"/></clipPath>
          <clipPath id="b"><path d="M10 10 H75 L55 90 Z"/></clipPath>
          <clipPath id="c"><path d="M0 0 H60 V90 Z"/></clipPath>
          <clipPath id="relative" clipPathUnits="objectBoundingBox"><path d="M0 0 H1 V1 Z"/></clipPath>
        </defs>
        <g inkscape:groupmode="layer" id="work">
          <path id="plain" d="M0 10 H50"/>
          <g id="outer" clip-path="url(#a)"><path id="inner" clip-path="url(#c)" d="M0 0 H60 V70 Z"/></g>
          <g><path id="other" clip-path="url(#b)" d="M0 0 H100 V100 Z"/></g>
          <path transform="translate(100)" clip-path="url(#a)" d="M0 0 H90 V90 Z"/>
          <path display="none" clip-path="url(#c)" d="M10 10 H60 V80 Z"/>
          <path sodipodi:insensitive="1" clip-path="url(#c)" d="M10 10 H60 V80 Z"/>
          <path id="bbox" clip-path="url(#relative)" d="M10 10 H60 V80 Z"/>
          <g inkscape:groupmode="layer"><path clip-path="url(#c)" d="M20 20 H75 V90 Z"/></g>
        </g>
        <g inkscape:groupmode="layer" id="empty"><path id="line" d="M0 0 H10"/></g>
        <path clip-path="url(#c)" d="M0 0 H50 V60 Z"/>
        </svg>)"""));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    auto selection = desktop->getSelection();
    auto item = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id)); };
    desktop->layerManager().setCurrentLayer(item("work"));
    desktop->getCanvasDrawing()->get_drawing()->update();
    selection->setList(std::vector{item("plain"), item("other")});
    auto const initial = selection->items_vector();
    EXPECT_FALSE(NodeTool::clipAction(desktop.get(), Action::EditMask));
    EXPECT_FALSE(NodeTool::clipAction(desktop.get(), Action::EditContents));
    EXPECT_EQ(selection->items_vector(), initial);
    selection->set(item("bbox"));
    EXPECT_FALSE(NodeTool::clipAction(desktop.get(), Action::EditMask));
    EXPECT_EQ(selection->single(), item("bbox"));
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), Action::SelectMasks));
    EXPECT_EQ(selection->size(), 2);
    EXPECT_TRUE(selection->includes(item("outer")));
    EXPECT_TRUE(selection->includes(item("other")));
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 7u);
    EXPECT_EQ(desktop->messageStack()->currentMessageType(), WARNING_MESSAGE);
    for (auto point : nodes->_selected_nodes->allPoints()) {
        EXPECT_LT(point->position().x(), desktop->doc2dt({100, 0}).x()); // Only the first use.
    }
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), Action::EditContents));
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 6u);
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), Action::EditMask));
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 7u);
    selection->set(item("line"));
    desktop->layerManager().setCurrentLayer(item("empty"));
    EXPECT_FALSE(NodeTool::clipAction(desktop.get(), Action::SelectMasks));
    EXPECT_EQ(selection->single(), item("line"));
    EXPECT_FALSE(NodeTool::clipAction(nullptr, Action::EditMask));
    desktop->setTool({});
    EXPECT_FALSE(NodeTool::clipAction(desktop.get(), Action::SelectMasks));
}

TEST_F(TypeSelectionCues, ClipRectangleCornerFollowsUndoAndRedo)
{
    using UI::Tools::NodeTool;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/grabsensitivity/value", 8);
    Preferences::get()->setInt("/options/dragtolerance/value", 0);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs><clipPath id='clip'><rect id='mask' x='20' y='30' width='80' height='60'/></clipPath></defs>"
        "<path id='owner' clip-path='url(#clip)' d='M0 0 H130 V120 H0 Z'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    DocumentUndo::setUndoSensitive(doc.get(), true);
    auto &snap = doc->getNamedView()->snap_manager.snapprefs;
    auto reset = scope_exit([&snap, saved = snap] { snap = saved; });
    snap.setSnapEnabledGlobally(false);
    auto nodes = dynamic_cast<NodeTool *>(desktop->getTool());
    auto owner = cast<SPItem>(doc->getObjectById("owner"));
    ASSERT_TRUE(nodes && owner && owner->getClipObject());
    desktop->getCanvasDrawing()->get_drawing()->update();
    desktop->getSelection()->set(owner);
    EXPECT_EQ(desktop->getCanvas()->get_grabbed_canvas_item(), nullptr);
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), NodeTool::ClipAction::EditMask));

    auto check = [&](bool converted, Geom::Point corner) {
        doc->ensureUpToDate();
        ASSERT_EQ(desktop->getSelection()->single(), owner);
        auto shape = doc->getObjectById("mask");
        ASSERT_TRUE(shape);
        ASSERT_EQ(shape->parent, owner->getClipObject());
        ASSERT_TRUE(converted ? is<SPPath>(shape) : is<SPRect>(shape));
        ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 4u);
        bool found = false;
        for (auto point : nodes->_selected_nodes->allPoints()) {
            auto node = dynamic_cast<UI::Node *>(point);
            ASSERT_TRUE(node);
            EXPECT_EQ(node->nodeList().subpathList().pm().item(), shape);
            if (Geom::distance(point->position(), desktop->doc2dt(corner)) < 1e-6) found = true;
        }
        EXPECT_TRUE(found) << corner;
    };
    ASSERT_NO_FATAL_FAILURE(check(false, {20, 30}));
    // Press just inside the mask, within grab distance of the upper left corner.
    ASSERT_NO_FATAL_FAILURE(dragPointer({22, 32}, {38, 42}));
    ASSERT_NO_FATAL_FAILURE(check(true, {36, 40}));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    ASSERT_NO_FATAL_FAILURE(check(false, {20, 30}));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(true, {36, 40});
}

TEST_F(TypeSelectionCues, ClipContentsFollowLocksAndUndo)
{
    using UI::Tools::NodeTool;
    auto restore = Preferences::get()->temporaryPreferences();
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs><clipPath id='clip'><path d='M0 0 H200 V120 H0 Z'/></clipPath></defs>"
        "<g id='owner' clip-path='url(#clip)'><rect id='art' x='20' y='30' width='80' height='60'/>"
        "<path d='M120 30 H160 V70 Z'/></g></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<NodeTool *>(desktop->getTool());
    auto owner = cast<SPItem>(doc->getObjectById("owner"));
    auto art = cast<SPItem>(doc->getObjectById("art"));
    ASSERT_TRUE(nodes && owner && art);
    auto const anchor_at = [&](Geom::Point at) -> UI::Node * {
        for (auto point : nodes->_selected_nodes->allPoints()) {
            auto node = dynamic_cast<UI::Node *>(point);
            if (node && Geom::distance(node->position(), desktop->doc2dt(at)) < 1e-6) return node;
        }
        return nullptr;
    };
    Geom::Point const corner(20, 30), moved(34, 42);
    desktop->getSelection()->set(owner);
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), NodeTool::ClipAction::EditContents));
    ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 7u);

    // Locking one child, as from the Objects panel, takes away only its own anchors.
    art->setLocked(true);
    doc->ensureUpToDate();
    EXPECT_FALSE(anchor_at(corner));
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 3u);
    auto second = cast<SPItem>(owner->lastChild());
    ASSERT_TRUE(second && second != art);
    second->setLocked(true);
    doc->ensureUpToDate();
    EXPECT_TRUE(nodes->_selected_nodes->allPoints().empty());
    second->setLocked(false);
    art->setLocked(false);
    doc->ensureUpToDate();
    ASSERT_EQ(nodes->_selected_nodes->allPoints().size(), 7u);

    // Dragging the anchor itself keeps the group selected. A press through the tool would pick
    // the rectangle instead, so make the drag's move and commit directly.
    DocumentUndo::setUndoSensitive(doc.get(), true);
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), NodeTool::ClipAction::EditContents));
    auto anchor = anchor_at(corner);
    ASSERT_TRUE(anchor);
    nodes->_selected_nodes->clear();
    nodes->_selected_nodes->insert(anchor);
    nodes->_selected_nodes->transform(Geom::Translate(desktop->doc2dt(moved) - desktop->doc2dt(corner)));
    nodes->_selected_nodes->signal_commit.emit(UI::COMMIT_MOUSE_MOVE);
    doc->ensureUpToDate();
    ASSERT_TRUE(is<SPPath>(doc->getObjectById("art")));
    ASSERT_TRUE(anchor_at(moved));
    ASSERT_EQ(desktop->getSelection()->single(), owner);

    // Undo puts a new rectangle in the group. The anchors must belong to it, not to the removed path.
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    auto const restored = doc->getObjectById("art");
    ASSERT_TRUE(is<SPRect>(restored));
    EXPECT_EQ(desktop->getSelection()->single(), owner);
    EXPECT_FALSE(anchor_at(moved));
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 7u);
    anchor = anchor_at(corner);
    ASSERT_TRUE(anchor);
    EXPECT_EQ(anchor->nodeList().subpathList().pm().item(), restored);

    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    auto const converted = doc->getObjectById("art");
    ASSERT_TRUE(is<SPPath>(converted));
    anchor = anchor_at(moved);
    ASSERT_TRUE(anchor);
    EXPECT_EQ(anchor->nodeList().subpathList().pm().item(), converted);
    EXPECT_EQ(nodes->_selected_nodes->allPoints().size(), 7u);
    desktop->getSelection()->clear();
    EXPECT_TRUE(nodes->_selected_nodes->allPoints().empty());
}

TEST_F(TypeSelectionCues, ClipCentreMovesASharedPathOnce)
{
    using UI::Tools::NodeTool;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/grabsensitivity/value", 8);
    Preferences::get()->setInt("/options/dragtolerance/value", 0);
    Preferences::get()->setBool("/options/preservetransform/value", true);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs><clipPath id='clip'><path d='M10 10 H60 V60 H10 Z'/></clipPath></defs>"
        "<g id='first' clip-path='url(#clip)'><rect width='80' height='80'/></g>"
        "<g id='second' transform='translate(120 40) scale(2)' clip-path='url(#clip)'>"
        "<rect width='80' height='80'/></g></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto &snap = doc->getNamedView()->snap_manager.snapprefs;
    auto reset = scope_exit([&snap, saved = snap] { snap = saved; });
    snap.setSnapEnabledGlobally(false);
    auto first = cast<SPItem>(doc->getObjectById("first"));
    auto second = cast<SPItem>(doc->getObjectById("second"));
    ASSERT_TRUE(first && second && first->getClipObject());
    ASSERT_EQ(first->getClipObject(), second->getClipObject());
    auto selection = desktop->getSelection();
    desktop->getCanvasDrawing()->get_drawing()->update();
    selection->set(first);
    ASSERT_TRUE(NodeTool::clipAction(desktop.get(), NodeTool::ClipAction::EditMask));

    // The command refuses two uses of one clip, but Shift+click on its outline can still add one.
    ASSERT_NO_FATAL_FAILURE(dragPointer({140, 110}, {140, 110}, GDK_SHIFT_MASK));
    ASSERT_EQ(selection->size(), 2);
    // The single definition moves once, and by the pointer's distance in the grabbed object.
    ASSERT_NO_FATAL_FAILURE(dragPointer({190, 110}, {200, 110}));
    auto const box = second->getClipObject()->geometricBounds(second->i2dt_affine());
    ASSERT_TRUE(box);
    EXPECT_LT(Geom::distance(box->midpoint(), desktop->doc2dt({200, 110})), 1e-6) << box->midpoint();
}

TEST_F(TypeSelectionCues, ClipCentreLeavesALockedOrHiddenOwnerAlone)
{
    using UI::Tools::NodeTool;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setInt("/options/grabsensitivity/value", 8);
    Preferences::get()->setInt("/options/dragtolerance/value", 0);
    Preferences::get()->setBool("/options/preservetransform/value", true);
    // The backdrop takes the press once the owner's centre no longer does.
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<defs><clipPath id='clip'><path d='M100 60 H160 V120 H100 Z'/></clipPath></defs>"
        "<rect width='320' height='200'/>"
        "<g id='owner' clip-path='url(#clip)'><rect x='80' y='40' width='100' height='100'/></g></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto &snap = doc->getNamedView()->snap_manager.snapprefs;
    auto reset = scope_exit([&snap, saved = snap] { snap = saved; });
    snap.setSnapEnabledGlobally(false);
    auto owner = cast<SPItem>(doc->getObjectById("owner"));
    ASSERT_TRUE(owner && owner->getClipObject());
    auto const centre = [&] {
        auto const box = owner->getClipObject()->geometricBounds(owner->i2doc_affine());
        return box ? box->midpoint() : Geom::Point();
    };
    for (bool hide : {false, true}) {
        SCOPED_TRACE(hide ? "hidden" : "locked");
        desktop->getCanvasDrawing()->get_drawing()->update();
        desktop->getSelection()->set(owner);
        EXPECT_EQ(desktop->getCanvas()->get_grabbed_canvas_item(), nullptr);
        ASSERT_TRUE(NodeTool::clipAction(desktop.get(), NodeTool::ClipAction::EditMask));
        // As from the Objects panel, while the mask is still being edited.
        if (hide) owner->setExplicitlyHidden(true);
        else owner->setLocked(true);
        doc->ensureUpToDate();
        ASSERT_FALSE(owner->isVisibleAndUnlocked(desktop->dkey));
        auto const before = centre();
        ASSERT_NO_FATAL_FAILURE(dragPointer(before, before + Geom::Point(10, 0)));
        EXPECT_LT(Geom::distance(centre(), before), 1e-6) << centre();
        owner->setLocked(false);
        doc->ensureUpToDate();
    }
}

TEST_F(TypeSelectionCues, TabCyclesTypeAndKeepsPathNodeSelection)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool("/options/kbselection/onlyvisible", true);
    Preferences::get()->setBool("/options/kbselection/onlysensitive", true);
    activate();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    // This in-memory desktop has no scrollbars. Keep the usual traversal without recentering.
    auto restore_cycle = scope_exit([old = SP_CYCLING] { SP_CYCLING = old; });
    SP_CYCLING = SP_CYCLE_SIMPLE;
    GdkKeymapKey *keys = nullptr;
    int count = 0;
    ASSERT_TRUE(gdk_display_map_keyval(gdk_display_get_default(), GDK_KEY_Tab, &keys, &count));
    auto free_keys = scope_exit([&] { g_free(keys); });
    ASSERT_GT(count, 0);
    auto tab = [&](bool backwards = false) {
        KeyPressEvent event;
        event.keycode = keys[0].keycode;
        event.group = keys[0].group;
        event.keyval = backwards ? GDK_KEY_ISO_Left_Tab : GDK_KEY_Tab;
        if (backwards) event.modifiers = GDK_SHIFT_MASK;
        return nodes->root_handler(event);
    };
    auto selection = desktop->getSelection();
    auto first = doc->getObjectById("first");
    auto second = doc->getObjectById("second");
    auto path = doc->getObjectById("path");
    auto check_type = [&](SPObject *expected, int y, int other) {
        ASSERT_EQ(selection->single(), expected);
        auto const image = render(*controls);
        auto const here = desktop->doc2dt({35., double(y)});
        auto const there = desktop->doc2dt({35., double(other)});
        EXPECT_EQ(pixel(*image, int(here.x()), int(here.y())), cyan);
        EXPECT_EQ(pixel(*image, int(there.x()), int(there.y())), 0u);
    };
    selection->set(first);
    ASSERT_TRUE(tab());
    check_type(second, 160, 120);
    ASSERT_TRUE(tab(true));
    check_type(first, 120, 160);

    selection->set(path);
    ASSERT_TRUE(tab());
    ASSERT_EQ(nodes->_selected_nodes->size(), 1u);
    auto const start = *nodes->_selected_nodes->begin();
    ASSERT_TRUE(tab());
    ASSERT_EQ(nodes->_selected_nodes->size(), 1u);
    EXPECT_NE(*nodes->_selected_nodes->begin(), start);
    ASSERT_TRUE(tab(true));
    ASSERT_EQ(nodes->_selected_nodes->size(), 1u);
    EXPECT_EQ(*nodes->_selected_nodes->begin(), start);
    EXPECT_EQ(selection->single(), path);
}

TEST_F(TypeSelectionCues, InlineKnotTracksFirstPositionedSpan)
{
    auto restore = Preferences::get()->temporaryPreferences();
    activate();
    auto check = [&](char const *id, Geom::Point sample, double y, std::optional<double> x = {}) {
        SCOPED_TRACE(id);
        SPKnot *knot = nullptr;
        ASSERT_NO_FATAL_FAILURE(selectInlineKnot(id, knot));
        auto const expected = desktop->doc2dt({x.value_or(0), y});
        EXPECT_NEAR(knot->pos.y(), expected.y(), 1e-5);
        if (x) EXPECT_NEAR(knot->pos.x(), expected.x(), 1e-5);
        auto const p = desktop->doc2dt(sample);
        for (int scale : {1, 2}) {
            auto const image = render(*controls, scale);
            EXPECT_EQ(pixel(*image, int(p.x() * scale), int(p.y() * scale)), cyan);
        }
    };
    // Point type has a font-dependent width. Its first line fixes the diamond's Y.
    check("child-y", {35, 80}, 80);
    // Quarter-turn maps the first line's (140,80) handle to (120,150).
    check("wrapped-child-y", {120, 45}, 150, 120);
    check("vertical-child-x", {180, 35}, 140, 180);
    // A positioned span must not replace an explicit origin, including zero.
    check("explicit-zero", {35, 80}, 0);
    check("point", {35, 40}, 40);
}

TEST_F(TypeSelectionCues, PointKnotIncludesRelativeBaselineOffsets)
{
    auto restore = Preferences::get()->temporaryPreferences();
    activate();
    auto check = [&](char const *id, Geom::Point sample, Geom::Dim2 axis) {
        SCOPED_TRACE(id);
        SPKnot *knot = nullptr;
        ASSERT_NO_FATAL_FAILURE(selectInlineKnot(id, knot));
        // The advance depends on the font. The other coordinate is fixed by the baseline.
        auto const p = desktop->doc2dt(sample);
        EXPECT_NEAR(knot->pos[axis], p[axis], 1e-5);
        for (int scale : {1, 2}) {
            auto const image = render(*controls, scale);
            EXPECT_EQ(pixel(*image, int(p.x() * scale), int(p.y() * scale)), cyan);
        }
    };
    check("nested-dy", {35, 80}, Geom::Y);
    check("turned-dy", {140, 45}, Geom::X);
    check("vertical-dx", {180, 35}, Geom::X);
}

TEST_F(TypeSelectionCues, LiveCornerDotAndHitAreaKeepNearbyAnchorClickable)
{
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool(UI::LiveCorners::show_widgets_preference, true);
    Preferences::get()->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    activate();
    auto path = cast<SPPath>(doc->getObjectById("path"));
    ASSERT_TRUE(path);
    desktop->getSelection()->set(path);
    // Changing the selected path refreshes its actual widgets synchronously. The
    // second subpath puts an anchor's hit area across the enlarged corner target.
    path->setAttribute("d", "M40 40H220V160H40Z M64 55H180");
    doc->ensureUpToDate();
    controls->update(true);
    auto const c = 40. + 21. / std::sqrt(2.);
    auto const center = desktop->doc2dt({c, c});
    auto widget = dynamic_cast<CanvasItemCtrl *>(controls->pick_item(center));
    ASSERT_TRUE(widget);
    ASSERT_EQ(widget->get_name(), "CanvasItemCtrl:LiveCorner");
    // The 6.5 px styled circle gains 2 px radially, without square corners.
    EXPECT_EQ(controls->pick_item(center - Geom::Point(5, 0)), widget);
    EXPECT_FALSE(widget->contains(center - Geom::Point(5.5, 0)));
    EXPECT_FALSE(widget->contains(center - Geom::Point(4, 4)));
    auto const overlap = center + Geom::Point(4.8, 0);
    EXPECT_TRUE(widget->contains(overlap));
    auto winner = controls->pick_item(overlap);
    ASSERT_TRUE(winner);
    EXPECT_EQ(winner->get_name(), "CanvasItemCtrl:Node");

    auto ordinary = make_canvasitem<CanvasItemCtrl>(controls, CANVAS_ITEM_CTRL_TYPE_BOX_RADIUS, center);
    for (int scale : {1, 2}) {
        for (bool hover : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "scale " << scale << " hover " << hover);
            auto x = int(center.x() * scale), y = int(center.y() * scale);
            widget->set_normal(false);
            ordinary->set_normal(false);
            widget->set_hover(hover);
            ordinary->set_hover(hover);
            auto const plain = render(*widget, scale);
            auto const box = render(*ordinary, scale);
            auto const bytes = box->get_stride() * box->get_height();
            EXPECT_EQ(std::memcmp(plain->get_data(), box->get_data(), bytes), 0);
            EXPECT_FALSE(ordinary->contains(center - Geom::Point(5, 0)));
            widget->set_selected();
            ordinary->set_selected();
            auto const selected = render(*widget, scale);
            auto const other = render(*ordinary, scale);
            // Dark central dot on both the white and the blue fill, no ink in the extra hit area.
            auto const dot = pixel(*selected, x, y);
            EXPECT_EQ(dot >> 24, 255u);
            EXPECT_LT(dot & 255u, 80u);
            EXPECT_GT(pixel(*other, x, y) & 255u, 160u);
            EXPECT_EQ(pixel(*selected, x - 5 * scale, y), 0u);
            widget->set_selected(false);
            auto const cleared = render(*widget, scale);
            EXPECT_EQ(std::memcmp(plain->get_data(), cleared->get_data(), bytes), 0);
        }
    }
}

TEST_F(TypeSelectionCues, LiveCornerClickTogglesOneMemberAcrossObjects)
{
    groupedCorners(CornerAction::Click);
}

TEST_F(TypeSelectionCues, CurvedCornerPopupFitsAndReopensOneRound)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    using namespace UI::LiveCorners;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->setBool(show_widgets_preference, true);
    Preferences::get()->setDouble(maximum_angle_preference, 180.);
    auto old = Model::fromPath(sp_svg_read_pathv("M20 40 H120 C120 70 180 110 160 140"));
    ASSERT_EQ(old.corners.size(), 1u);
    old.corners[0].radius = 10;
    auto const legacy = old.render();
    auto const svg = std::string(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape'"
        " width='320' height='200'><path id='curve' d='M20 40 H120 C120 70 180 110 160 140'/>"
        "<path id='loop' d='M180 40 H260 C260 130 280 -40 270 140'/>"
        "<path id='legacy' d='") + sp_svg_write_path(legacy) + "' inkscape:live-corners='" + old.write() + "'/></svg>";
    doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto context = Glib::MainContext::get_default();
    auto flush = [&] {
        doc->ensureUpToDate();
        for (int i = 0; i < 200 && context->pending(); ++i) context->iteration(false);
    };
    desktop->getSelection()->set(doc->getObjectById("curve"));
    flush();
    Gtk::Window host;
    host.set_default_size(320, 200);
    host.set_child(*desktop->getCanvas());
    auto detach = scope_exit([&] {
        gtk_window_set_focus(host.gobj(), nullptr);
        host.set_visible(false);
        flush();
        host.unset_child();
    });
    host.present();
    flush();
    DocumentUndo::setUndoSensitive(doc.get(), true);
    for (auto id : {"curve", "loop", "legacy"}) {
        bool const approximate = std::string_view(id) != "curve";
        bool const restyle = std::string_view(id) == "legacy";
        SCOPED_TRACE(id);
        auto item = doc->getObjectById(id);
        ASSERT_TRUE(item);
        if (desktop->getSelection()->singleItem() != item) desktop->getSelection()->set(item);
        desktop->getCanvasDrawing()->get_drawing()->update();
        flush();
        DocumentUndo::clearUndo(doc.get());
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        auto const offset = 21. / std::sqrt(2.) / desktop->current_zoom();
        auto const at = restyle ? (legacy[0][1].initialPoint() + legacy[0][1].finalPoint()) / 2
                                : Geom::Point(approximate ? 260. : 120., 40.);
        auto const pos = desktop->doc2dt(at + Geom::Point(-offset, offset));
        controls->update(true);
        auto widget = controls->pick_item(pos * desktop->getCanvas()->get_geom_affine());
        ASSERT_TRUE(widget);
        ASSERT_EQ(widget->get_name(), "CanvasItemCtrl:LiveCorner");
        ButtonPressEvent press;
        press.button = 1;
        press.pos = desktop->d2w(pos);
        ASSERT_TRUE(widget->handle_event(press));
        press.num_press = 2;
        ASSERT_TRUE(widget->handle_event(press));
        ButtonReleaseEvent release;
        release.button = 1;
        release.modifiers = GDK_BUTTON1_MASK;
        release.pos = press.pos;
        ASSERT_TRUE(widget->handle_event(release));
        flush();
        Gtk::Popover *popup = nullptr;
        for (auto child = desktop->getCanvas()->get_first_child(); child; child = child->get_next_sibling()) {
            if (auto pop = dynamic_cast<Gtk::Popover *>(child); pop && pop->get_visible()) popup = pop;
        }
        ASSERT_TRUE(popup && popup->get_child());
        Gtk::SpinButton *radius = nullptr;
        for (auto child = popup->get_child()->get_first_child(); child; child = child->get_next_sibling()) {
            if (auto spin = dynamic_cast<Gtk::SpinButton *>(child)) radius = spin;
        }
        auto title = dynamic_cast<Gtk::Label *>(popup->get_child()->get_first_child());
        ASSERT_TRUE(radius && title);
        if (restyle) {
            EXPECT_EQ(title->get_text(), _("Approximate radius"));
            Gtk::DropDown *style = nullptr;
            for (auto child = title->get_next_sibling(); child; child = child->get_next_sibling()) {
                if ((style = dynamic_cast<Gtk::DropDown *>(child))) break;
            }
            ASSERT_TRUE(style);
            style->set_selected(unsigned(Style::Inverted));
        } else {
            radius->set_text("10");
            radius->update();
        }
        EXPECT_EQ(title->get_text(), approximate ? _("Approximate radius") : _("Corners"));
        // End entry focus on the private window before the next selection
        // destroys the old path's popup and Windows input context.
        gtk_window_set_focus(host.gobj(), nullptr);
        popup->popdown();
        flush();

        auto const saved = sp_repr_save_buf(doc->getReprDoc());
        auto reopened = SPDocument::createNewDocFromMem(saved.raw());
        ASSERT_TRUE(reopened);
        reopened->ensureUpToDate();
        auto copy = reopened->getObjectById(id);
        ASSERT_TRUE(copy && copy->getAttribute("d"));
        auto model = Model::read(copy->getAttribute(attribute));
        ASSERT_TRUE(model);
        ASSERT_TRUE(model->reconcile(sp_svg_read_pathv(copy->getAttribute("d"))));
        ASSERT_EQ(model->corners.size(), 1u);
        EXPECT_NEAR(model->corners[0].radius, 10, 1e-6);
        EXPECT_EQ(model->approximateRadius(0), approximate);
        EXPECT_EQ(model->corners[0].circular, !approximate);
        if (restyle) {
            EXPECT_EQ(model->corners[0].style, Style::Inverted);
            auto const after = model->render();
            ASSERT_EQ(after[0].size_open(), 3u);
            EXPECT_LT(Geom::distance(legacy[0][1].initialPoint(), after[0][1].initialPoint()), 1e-5);
            EXPECT_LT(Geom::distance(legacy[0][1].finalPoint(), after[0][1].finalPoint()), 1e-5);
        }
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        flush();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        flush();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), saved);
    }
}

TEST_F(TypeSelectionCues, GroupedCornersPopupChangesBothObjectsInOneUndo)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::AcceptPopup);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupAcceptsPendingRadiusOnStyleChange)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::ChangeStyle);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupAcceptsPendingRadiusOnClose)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::ClosePending);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupCalculatesRadiusOnReturn)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::CalculateRadius);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupInvalidRadiusCancelsPreview)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::InvalidRadius);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupCancelsWhenPeerIsReleased)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::ReleasePeer);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupCancelsWhenItsOwnerIsReleased)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::ReleaseLeader);
}

TEST_F(TypeSelectionCues, GroupedCornersPopupCannotOverwriteAnotherEdit)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    groupedCorners(CornerAction::ReplacePeer);
}

void TypeSelectionCues::groupedCorners(CornerAction action)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<path id='left' d='M30 30H130V130H30Z'/><path id='right' d='M180 30H280V130H180Z'/>"
        "</svg>"));
    ASSERT_TRUE(doc);
    bool const calculate = action == CornerAction::CalculateRadius;
    if (calculate) doc->getNamedView()->setDisplayUnit("mm");
    doc->ensureUpToDate();
    activate();
    auto left = doc->getObjectById("left"), right = doc->getObjectById("right");
    ASSERT_TRUE(left && right);
    desktop->getSelection()->setList(std::vector{left, right});
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    double saved_radius = 0;
    auto click = [&](double x, unsigned modifiers = 0, bool twice = false) {
        controls->update(true);
        auto const offset = saved_radius * .5 + 21. / std::sqrt(2.) / desktop->current_zoom();
        auto const pos = desktop->doc2dt({x + offset, 30. + offset});
        auto widget = controls->pick_item(pos * desktop->getCanvas()->get_geom_affine());
        ASSERT_TRUE(widget);
        ASSERT_EQ(widget->get_name(), "CanvasItemCtrl:LiveCorner");
        ButtonPressEvent press;
        press.button = 1;
        press.modifiers = modifiers;
        press.pos = desktop->d2w(pos);
        ASSERT_TRUE(widget->handle_event(press));
        if (twice) {
            press.num_press = 2;
            ASSERT_TRUE(widget->handle_event(press));
        }
        ButtonReleaseEvent release;
        release.button = 1;
        release.modifiers = modifiers | GDK_BUTTON1_MASK;
        release.pos = press.pos;
        ASSERT_TRUE(widget->handle_event(release));
    };
    auto check = [&](bool first, bool second) {
        auto image = render(*controls);
        auto dot = [&](double x) {
            auto const pos = desktop->doc2dt({x + 21. / std::sqrt(2.), 30. + 21. / std::sqrt(2.)});
            auto color = pixel(*image, int(pos.x()), int(pos.y()));
            return (color >> 24) == 255 && (color & 255) < 80;
        };
        EXPECT_EQ(dot(30), first);
        EXPECT_EQ(dot(180), second);
    };
    ASSERT_NO_FATAL_FAILURE(click(30));
    check(true, false);
    ASSERT_NO_FATAL_FAILURE(click(180, GDK_SHIFT_MASK));
    check(true, true);
    ASSERT_NO_FATAL_FAILURE(click(30));
    check(false, true);
    ASSERT_NO_FATAL_FAILURE(click(30, GDK_SHIFT_MASK));
    check(true, true);
    ASSERT_NO_FATAL_FAILURE(click(180, GDK_SHIFT_MASK));
    check(true, false);
    ASSERT_NO_FATAL_FAILURE(click(30));
    check(false, false);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    if (action == CornerAction::Click) {
        // A peer can lose its corners without losing its object selection.
        // Its stale widget must not constrain or join the next edit.
        ASSERT_NO_FATAL_FAILURE(click(30));
        ASSERT_NO_FATAL_FAILURE(click(180, GDK_SHIFT_MASK));
        right->setAttribute("d", "M180 30H280");
        doc->ensureUpToDate();
        for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
        controls->update(true);
        auto const c = 30. + 21. / std::sqrt(2.);
        ASSERT_NO_FATAL_FAILURE(dragCorner({c, c}, {8, 8}));
        EXPECT_TRUE(left->getAttribute(UI::LiveCorners::attribute));
        EXPECT_FALSE(right->getAttribute(UI::LiveCorners::attribute));
        EXPECT_STREQ(right->getAttribute("d"), "M180 30H280");
        return;
    }

    // The second press goes through the same pair of events sent by Canvas.
    // The first release removes one member. Opening Corners must restore it.
    Gtk::Window host;
    host.set_default_size(320, 200);
    host.set_child(*desktop->getCanvas());
    auto flush = [&] {
        for (int i = 0; i < 200 && context->pending(); ++i) context->iteration(false);
    };
    auto detach = scope_exit([&] {
        // End text input while the popup and its host still belong to
        // the same window, before the next fixture creates a canvas.
        gtk_window_set_focus(host.gobj(), nullptr);
        host.set_visible(false);
        flush();
        host.unset_child();
    });
    host.present();
    flush();
    ASSERT_NO_FATAL_FAILURE(click(30));
    ASSERT_NO_FATAL_FAILURE(click(180, GDK_SHIFT_MASK));
    ASSERT_NO_FATAL_FAILURE(click(30));
    ASSERT_NO_FATAL_FAILURE(click(30, 0, true));
    flush();
    Gtk::Popover *popup = nullptr;
    for (auto child = desktop->getCanvas()->get_first_child(); child; child = child->get_next_sibling()) {
        if (auto candidate = dynamic_cast<Gtk::Popover *>(child); candidate && candidate->get_visible()) {
            popup = candidate;
            break;
        }
    }
    ASSERT_TRUE(popup && popup->get_child());
    Gtk::SpinButton *radius = nullptr;
    for (auto child = popup->get_child()->get_first_child(); child; child = child->get_next_sibling()) {
        if (auto spin = dynamic_cast<Gtk::SpinButton *>(child)) radius = spin;
    }
    ASSERT_TRUE(radius);
    auto title = dynamic_cast<Gtk::Label *>(popup->get_child()->get_first_child());
    ASSERT_TRUE(title);
    EXPECT_EQ(title->get_text(), _("Corners"));
    radius->set_text("500");
    radius->update();
    EXPECT_NEAR(radius->get_value(), calculate ? 100. * 25.4 / 96 : 100., .001);
    EXPECT_EQ(title->get_text(), _("Radius limit reached"));
    radius->set_text(action == CornerAction::ClosePending ? "12.345678" : "12");
    if (calculate) {
        auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(popup->gobj()));
        auto cleanup = scope_exit([&] { g_object_unref(controllers); });
        auto submit = [&] {
            gboolean handled = FALSE;
            for (guint i = 0; i < g_list_model_get_n_items(controllers) && !handled; ++i) {
                auto item = g_list_model_get_item(controllers, i);
                auto unref = scope_exit([&] { g_object_unref(item); });
                if (GTK_IS_EVENT_CONTROLLER_KEY(item) &&
                    gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(item)) == GTK_PHASE_CAPTURE) {
                    g_signal_emit_by_name(item, "key-pressed", GDK_KEY_Return, 0u, 0u, &handled);
                }
            }
            return handled;
        };
        ASSERT_TRUE(radius->grab_focus());
        radius->set_text("1/8 in +");
        ASSERT_TRUE(submit());
        EXPECT_TRUE(popup->get_visible());
        EXPECT_EQ(radius->get_text(), "1/8 in +");
        EXPECT_TRUE(radius->has_css_class("error"));
        EXPECT_EQ(title->get_text(), _("Invalid radius"));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        // The unlabelled term uses mm. Each half contributes 12 document pixels.
        radius->set_text("1/8 in + 3.175");
        ASSERT_TRUE(submit());
        flush();
        EXPECT_FALSE(popup->get_visible());
        EXPECT_FALSE(radius->has_css_class("error"));
    } else if (action == CornerAction::ChangeStyle || action == CornerAction::InvalidRadius) {
        Gtk::DropDown *style = nullptr;
        for (auto child = title->get_next_sibling(); child; child = child->get_next_sibling()) {
            if (auto list = dynamic_cast<Gtk::DropDown *>(child)) { style = list; break; }
        }
        ASSERT_TRUE(style);
        if (action == CornerAction::InvalidRadius) {
            auto const limit = radius->get_value();
            for (auto input : {"-1", "1e10", "2 deg", "1 / 0", "3 *"}) {
                SCOPED_TRACE(input);
                radius->set_text(input);
                radius->update(); // Focus can leave the spin before a dropdown changes.
                EXPECT_EQ(radius->get_text(), input);
                EXPECT_EQ(radius->get_value(), limit);
                EXPECT_TRUE(radius->has_css_class("error"));
            }
            style->set_selected(unsigned(UI::LiveCorners::Style::Chamfer));
            EXPECT_EQ(style->get_selected(), unsigned(UI::LiveCorners::Style::Round));
            EXPECT_EQ(radius->get_text(), "3 *");
            radius->set_text("3 * 4");
            radius->update();
            EXPECT_EQ(radius->get_value(), 12.);
            EXPECT_FALSE(radius->has_css_class("error"));
            radius->set_text("2 mm +");
            popup->popdown();
            flush();
            doc->ensureUpToDate();
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
            EXPECT_FALSE(DocumentUndo::undo(doc.get()));
            return;
        }
        style->set_selected(unsigned(UI::LiveCorners::Style::Chamfer));
    } else if (action != CornerAction::ClosePending) {
        radius->update();
    }
    if (action != CornerAction::ClosePending) EXPECT_EQ(title->get_text(), _("Corners"));
    if (action == CornerAction::ReleasePeer || action == CornerAction::ReleaseLeader || action == CornerAction::ReplacePeer) {
        // The popup belongs to the left path. Losing or replacing either
        // outline must cancel both previews and dismiss the popup.
        ASSERT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        bool const leader = action == CornerAction::ReleaseLeader;
        auto survivor = leader ? right : left;
        if (action == CornerAction::ReplacePeer) {
            right->setAttribute("d", "M180 30H280");
            DocumentUndo::done(doc.get(), RC_("Undo", "Replace path"), "");
        } else {
            (leader ? left : right)->deleteObject();
            DocumentUndo::done(doc.get(), RC_("Undo", "Delete path"), "");
        }
        doc->ensureUpToDate();
        flush();
        if (action == CornerAction::ReplacePeer) {
            ASSERT_TRUE(doc->getObjectById("right"));
            EXPECT_STREQ(right->getAttribute("d"), "M180 30H280");
        } else {
            EXPECT_FALSE(doc->getObjectById(leader ? "left" : "right"));
            ASSERT_EQ(desktop->getSelection()->single(), survivor);
        }
        EXPECT_FALSE(survivor->getAttribute(UI::LiveCorners::attribute));
        EXPECT_STREQ(survivor->getAttribute("d"), leader ? "M180 30H280V130H180Z" : "M30 30H130V130H30Z");
        // The popup may have been destroyed along with a controller.
        for (auto child = desktop->getCanvas()->get_first_child(); child; child = child->get_next_sibling()) {
            if (auto candidate = dynamic_cast<Gtk::Popover *>(child)) {
                EXPECT_FALSE(candidate->get_visible());
                if (candidate->get_visible()) candidate->popdown();
            }
        }
        flush();
        if (action == CornerAction::ReplacePeer) {
            EXPECT_STREQ(right->getAttribute("d"), "M180 30H280");
            EXPECT_FALSE(right->getAttribute(UI::LiveCorners::attribute));
        }
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        flush();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        return;
    }
    if (!calculate) popup->popdown();
    flush();
    doc->ensureUpToDate();
    double common = 0;
    for (auto path : {left, right}) {
        auto model = UI::LiveCorners::Model::read(path->getAttribute(UI::LiveCorners::attribute));
        ASSERT_TRUE(model);
        unsigned positive = 0;
        for (auto const &corner : model->corners) {
            if (corner.radius <= 0) continue;
            ++positive;
            if (!common) common = corner.radius;
            EXPECT_DOUBLE_EQ(corner.radius, common);
            double const expected = calculate ? 24. : action == CornerAction::ClosePending ? 12.345678 : 12.;
            EXPECT_NEAR(corner.radius, expected, 1e-6);
            EXPECT_EQ(corner.style, action == CornerAction::ChangeStyle ? UI::LiveCorners::Style::Chamfer
                                                                       : UI::LiveCorners::Style::Round);
        }
        EXPECT_EQ(positive, 1u);
    }
    if (action == CornerAction::ClosePending) {
        auto const precise = sp_repr_save_buf(doc->getReprDoc());
        saved_radius = common;
        ASSERT_NO_FATAL_FAILURE(click(30));
        ASSERT_NO_FATAL_FAILURE(click(30, 0, true));
        flush();
        ASSERT_TRUE(popup->get_visible());
        EXPECT_EQ(radius->get_text(), "12.35");
        popup->popdown();
        flush();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), precise);
    }
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(TypeSelectionCues, LiveCornerSecondDragKeepsTheSubsetWithoutSelectingSplitEnds)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    prefs->setBool("/tools/nodes/show_handles", true);
    prefs->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<path id='shape' stroke='black' stroke-width='4' d='M40 40H240V160H40Z'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    auto path = doc->getObjectById("shape");
    ASSERT_TRUE(path);
    auto &points = *nodes->_selected_nodes;
    auto flush = [&] {
        doc->ensureUpToDate();
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
        controls->update(true);
    };
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    for (unsigned chosen : {1u, 3u}) {
        SCOPED_TRACE(chosen);
        desktop->getSelection()->clear();
        ASSERT_NO_FATAL_FAILURE(dragPointer({40, 40}, {40, 40}));
        if (chosen == 3) {
            ASSERT_NO_FATAL_FAILURE(dragPointer({240, 40}, {240, 40}, GDK_SHIFT_MASK));
            ASSERT_NO_FATAL_FAILURE(dragPointer({240, 160}, {240, 160}, GDK_SHIFT_MASK));
        }
        flush();
        ASSERT_EQ(points.size(), chosen);
        for (double step : {0., 8.}) {
            auto c = 40. + 21. / std::sqrt(2.) + step;
            ASSERT_NO_FATAL_FAILURE(dragCorner({c, c}, {8, 8}));
            flush();
            auto model = UI::LiveCorners::Model::read(path->getAttribute(UI::LiveCorners::attribute));
            ASSERT_TRUE(model);
            unsigned positive = 0;
            for (auto const &corner : model->corners) {
                if (corner.radius <= 0) continue;
                ++positive;
                EXPECT_NEAR(corner.radius, 16 + 2 * step, .001);
            }
            EXPECT_EQ(positive, chosen);
            EXPECT_TRUE(points.empty());
            EXPECT_EQ(points.allPoints().size(), 4u + chosen);
            for (auto point : points.allPoints()) {
                auto node = dynamic_cast<UI::Node *>(point);
                ASSERT_TRUE(node);
                EXPECT_FALSE(node->front()->visible());
                EXPECT_FALSE(node->back()->visible());
            }
        }
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        flush();
        EXPECT_FALSE(path->getAttribute(UI::LiveCorners::attribute));
        EXPECT_EQ(points.allPoints().size(), 4u);
    }
}

TEST_F(TypeSelectionCues, LiveCornerSelectionBelongsToOnePathAtASharedPoint)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    prefs->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<path id='shape' transform='translate(20 20)' d='M40 40H240V160H40Z M40 40H0V0H40Z M40 40L20 95'/>"
        "<path id='other' d='M60 60V10H170V60Z'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto &points = *tool->_selected_nodes;
    auto shape = doc->getObjectById("shape"), other = doc->getObjectById("other");
    ASSERT_TRUE(shape && other);
    desktop->getSelection()->setList(std::vector{shape, other});
    // Three subpaths and another object meet here. Choose only the first
    // rectangle's top left corner and the open path's far endpoint.
    for (auto point : points.allPoints()) {
        auto node = dynamic_cast<UI::Node *>(point);
        ASSERT_TRUE(node);
        if (Geom::are_near(node->position(), desktop->doc2dt({40, 115})) ||
            (Geom::are_near(node->position(), desktop->doc2dt({60, 60})) &&
             node->nodeToward(node->front()) &&
             Geom::are_near(node->nodeToward(node->front())->position(), desktop->doc2dt({260, 60})))) {
            points.insert(node);
        }
    }
    ASSERT_EQ(points.size(), 2u);
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
    controls->update(true);
    auto w = 60 + 21. / std::sqrt(2.);
    ASSERT_NO_FATAL_FAILURE(dragCorner({w, w}, {8, 8}));
    auto model = UI::LiveCorners::Model::read(shape->getAttribute(UI::LiveCorners::attribute));
    ASSERT_TRUE(model);
    ASSERT_EQ(model->corners.size(), 8u);
    for (auto const &c : model->corners) {
        EXPECT_NEAR(c.radius, c.path == 0 && c.node == 0 ? 16. : 0., .001);
    }
    EXPECT_FALSE(other->getAttribute(UI::LiveCorners::attribute));
    ASSERT_EQ(points.size(), 1u);
    EXPECT_TRUE(Geom::are_near((*points.begin())->position(), desktop->doc2dt({40, 115})));
}

TEST_F(TypeSelectionCues, LiveCornerSplitPreservesAnUnrelatedCusp)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    prefs->setInt("/options/dragtolerance/value", 1);
    // A tangent-looking handle has deliberately been freed on the right.
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
        "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd'>"
        "<path id='shape' d='M40 40H220C231 40 240 49 240 60V160H40Z' sodipodi:nodetypes='cccccc'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto path = doc->getObjectById("shape");
    ASSERT_TRUE(path);
    desktop->getSelection()->set(path);
    auto &points = *tool->_selected_nodes;
    for (auto point : points.allPoints()) {
        if (Geom::are_near(point->position(), desktop->doc2dt({40, 40})) ||
            Geom::are_near(point->position(), desktop->doc2dt({240, 60}))) points.insert(point);
    }
    ASSERT_EQ(points.size(), 2u);
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
    controls->update(true);
    auto w = 40 + 21. / std::sqrt(2.);
    ASSERT_NO_FATAL_FAILURE(dragCorner({w, w}, {8, 8}));
    ASSERT_EQ(points.size(), 1u);
    auto remaining = dynamic_cast<UI::Node *>(*points.begin());
    ASSERT_TRUE(remaining);
    EXPECT_TRUE(Geom::are_near(remaining->position(), desktop->doc2dt({240, 60})));
    EXPECT_EQ(remaining->type(), UI::NODE_CUSP);
    // The first and last letters are the two copies of the seam node.
    EXPECT_STREQ(path->getAttribute("sodipodi:nodetypes"), "sccccss");
}

TEST_F(TypeSelectionCues, LiveCornerNativeRectangleWithSharedSideEndpoints)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    prefs->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<rect id='pill' x='40' y='40' width='200' height='120' rx='20' ry='60'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto &points = *tool->_selected_nodes;
    desktop->getSelection()->set(doc->getObjectById("pill"));
    ASSERT_EQ(points.allPoints().size(), 6u);
    for (auto point : points.allPoints()) {
        if (Geom::are_near(point->position(), desktop->doc2dt({60, 40}))) points.insert(point);
    }
    ASSERT_EQ(points.size(), 1u);
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
    controls->update(true);
    auto d = 21. / std::sqrt(10.);
    ASSERT_NO_FATAL_FAILURE(dragCorner({50 + d, 70 + 3 * d}, {-4, -12}));
    auto path = doc->getObjectById("pill");
    ASSERT_TRUE(path);
    auto model = UI::LiveCorners::Model::read(path->getAttribute(UI::LiveCorners::attribute));
    ASSERT_TRUE(model);
    ASSERT_EQ(model->corners.size(), 4u);
    for (auto const &c : model->corners) EXPECT_NEAR(c.radius, c.node == 0 ? 12. : 20., .001);
    ASSERT_EQ(points.size(), 1u);
    EXPECT_TRUE(Geom::are_near((*points.begin())->position(), desktop->doc2dt({52, 40}), .001));
}

TEST_F(TypeSelectionCues, LiveCornerSplitDoesNotPromoteSegmentEndsToAnchors)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    prefs->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200'>"
        "<path id='shape' d='M40 40H240V140H40 M40 180H240'/></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto path = doc->getObjectById("shape");
    ASSERT_TRUE(path);
    desktop->getSelection()->set(path);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto &points = *tool->_selected_nodes;
    auto at = [&](double x, double y) -> UI::Node * {
        for (auto point : points.allPoints()) {
            if (Geom::are_near(point->position(), desktop->doc2dt({x, y}))) return dynamic_cast<UI::Node *>(point);
        }
        return nullptr;
    };
    points.selectSegment(at(40, 40), at(240, 40), false);
    points.selectSegment(at(40, 180), at(240, 180), true);
    ASSERT_EQ(points.size(), 4u);
    for (double step : {0., 8.}) {
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
        controls->update(true);
        auto w = 21. / std::sqrt(2.) + step;
        ASSERT_NO_FATAL_FAILURE(dragCorner({240 - w, 40 + w}, {-8, 8}));
        // The first segment lost its old end. The separate segment remains
        // an edge, so neither end becomes an individually selected anchor.
        ASSERT_TRUE(at(40, 40) && at(40, 180) && at(240, 180));
        EXPECT_FALSE(at(40, 40)->selected());
        EXPECT_TRUE(points.segmentSelected(at(40, 180), at(240, 180)));
        for (auto point : points) EXPECT_FALSE(points.individuallySelected(point));
        ASSERT_EQ(points.size(), 2u);
        auto model = UI::LiveCorners::Model::read(path->getAttribute(UI::LiveCorners::attribute));
        ASSERT_TRUE(model);
        ASSERT_EQ(model->corners.size(), 2u);
        EXPECT_NEAR(model->corners[0].radius, 16. + 2 * step, .001);
        EXPECT_EQ(model->corners[1].radius, 0.);
    }
    auto shape = cast<SPPath>(path);
    ASSERT_TRUE(shape && shape->curveForEdit());
    ASSERT_EQ(shape->curveForEdit()->size(), 2u);
    auto const rounded = (*shape->curveForEdit())[0];
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    tool->deleteSelected();
    doc->ensureUpToDate();
    ASSERT_TRUE(shape->curveForEdit());
    ASSERT_EQ(shape->curveForEdit()->size(), 1u);
    EXPECT_TRUE(Geom::are_near((*shape->curveForEdit())[0], rounded, 1e-6));
    auto model = UI::LiveCorners::Model::read(shape->getAttribute(UI::LiveCorners::attribute));
    EXPECT_TRUE(model && model->hasRounding());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
}

TEST_F(TypeSelectionCues, LiveCornerMixedPeersKeepTheirChosenCornersOnASecondDrag)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool(UI::LiveCorners::show_widgets_preference, true);
    prefs->setDouble(UI::LiveCorners::maximum_angle_preference, 180.);
    prefs->setInt("/options/dragtolerance/value", 1);
    doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
        "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape'>"
        "<path id='left' d='M30 30H118 C124.627417 30 130 35.372583 130 42 V130 H30Z' "
        "inkscape:live-corners='1|M30 30H130V130H30Z|0,1,12,0,0;'/><path id='right' d='M180 30H280V130H180Z'/>"
        "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto &points = *tool->_selected_nodes;
    auto left = doc->getObjectById("left"), right = doc->getObjectById("right");
    ASSERT_TRUE(left && right);
    desktop->getSelection()->setList(std::vector{left, right});
    for (auto point : points.allPoints()) {
        if (Geom::are_near(point->position(), desktop->doc2dt({118, 30})) ||
            Geom::are_near(point->position(), desktop->doc2dt({180, 30}))) points.insert(point);
    }
    ASSERT_EQ(points.size(), 2u);
    for (double step : {0., 8.}) {
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
        controls->update(true);
        auto offset = 21. / std::sqrt(2.) + step;
        ASSERT_NO_FATAL_FAILURE(dragCorner({180. + offset, 30. + offset}, {8, 8}));
        // Keep the deliberately chosen left endpoint. Neither new point on
        // the right was chosen, but both shapes still share the adjustment.
        EXPECT_EQ(points.size(), 1u);
        for (auto item : {left, right}) {
            auto model = UI::LiveCorners::Model::read(item->getAttribute(UI::LiveCorners::attribute));
            ASSERT_TRUE(model);
            unsigned positive = 0;
            for (auto const &corner : model->corners) {
                if (corner.radius <= 0) continue;
                ++positive;
                EXPECT_NEAR(corner.radius, 16 + 2 * step, .001);
            }
            EXPECT_EQ(positive, 1u);
        }
    }
}

TEST_F(TypeSelectionCues, HandleMoveLeavesTheTangentOnlyForAnIntactLiveRound)
{
    auto restore = Preferences::get()->temporaryPreferences();
    // Identical tangent cubics. The stale record specifies a different upper radius.
    std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='320' height='200' "
                      "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape'>";
    for (std::string id : {"ordinary", "stale", "live"}) {
        svg += "<path id='" + id + "' d='M20 20H160 C171.045695 20 180 28.954305 180 40 "
               "V100 C180 111.045695 171.045695 120 160 120 H20Z'";
        if (id != "ordinary") {
            svg += " inkscape:live-corners='1|M20 20H180V120H20Z|0,1,";
            svg += id == "live" ? "20" : "21";
            svg += ",0,0;0,2,20,0,0;'";
        }
        svg += "/>";
    }
    doc = SPDocument::createNewDocFromMem(std::string_view(svg += "</svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    activate();
    auto tool = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(tool);
    auto &points = *tool->_selected_nodes;
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    for (std::string id : {"ordinary", "stale", "live"}) {
        SCOPED_TRACE(id);
        auto path = doc->getObjectById(id.c_str());
        ASSERT_TRUE(path);
        desktop->getSelection()->set(path);
        auto const original = sp_repr_save_buf(doc->getReprDoc());
        for (bool end : {false, true}) {
            SCOPED_TRACE(end);
            UI::Node *first = nullptr, *last = nullptr;
            for (auto point : points.allPoints()) {
                auto node = dynamic_cast<UI::Node *>(point);
                ASSERT_TRUE(node);
                if (Geom::are_near(node->position(), desktop->doc2dt({160, 20}))) first = node;
                if (Geom::are_near(node->position(), desktop->doc2dt({180, 40}))) last = node;
            }
            ASSERT_TRUE(first && last);
            auto handle = end ? last->back() : first->front();
            auto partner = end ? first->front() : last->back();
            ASSERT_EQ(handle->parent()->type(), UI::NODE_SMOOTH);
            auto const old = handle->position(), other = partner->position();
            auto const target = old + (end ? Geom::Point(7, 0) : Geom::Point(0, 7));
            handle->move(target);
            EXPECT_EQ(partner->position(), other);
            EXPECT_TRUE(handle->other()->isDegenerate());
            if (id != "live") {
                EXPECT_LT(Geom::distance(handle->position(), old), 1e-6);
                EXPECT_EQ(handle->parent()->type(), UI::NODE_SMOOTH);
                continue;
            }
            ASSERT_LT(Geom::distance(handle->position(), target), 1e-6);
            EXPECT_EQ(handle->parent()->type(), UI::NODE_CUSP);
            points.signal_commit.emit(UI::COMMIT_MOUSE_MOVE);
            auto model = UI::LiveCorners::Model::read(path->getAttribute(UI::LiveCorners::attribute));
            ASSERT_TRUE(model);
            unsigned intact = 0;
            for (auto const &corner : model->corners) if (corner.radius > 0) ++intact;
            EXPECT_EQ(intact, 1u);
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
            doc->ensureUpToDate();
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
            EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        }
    }
}

TEST_F(TypeSelectionCues, InlineKnotMatchesCornerAndKeepsShaperHitArea)
{
    auto restore = Preferences::get()->temporaryPreferences();
    activate();
    for (auto id : {"point", "inline"}) {
        SPKnot *knot = nullptr;
        ASSERT_NO_FATAL_FAILURE(selectInlineKnot(id, knot));
        auto &ctrl = *knot->ctrl;
        ASSERT_TRUE(ctrl.is_visible());
        ASSERT_TRUE(ctrl.is_pickable());
        auto corner = make_canvasitem<CanvasItemCtrl>(controls, CANVAS_ITEM_CTRL_TYPE_NODE_CUSP, knot->pos);
        auto old = make_canvasitem<CanvasItemCtrl>(controls, CANVAS_ITEM_CTRL_TYPE_SHAPER, knot->pos);
        for (int size : {3, 6}) {
            Preferences::get()->setInt("/options/grabsize/value", size);
            controls->update_canvas_item_ctrl_sizes(size);
            auto const actual = render(ctrl);
            auto const marker = render(*corner);
            auto const former = render(*old);
            auto const bytes = actual->get_stride() * actual->get_height();
            EXPECT_EQ(std::memcmp(actual->get_data(), marker->get_data(), bytes), 0);
            EXPECT_NE(std::memcmp(actual->get_data(), former->get_data(), bytes), 0);
            ASSERT_TRUE(old->get_bounds());
            ASSERT_TRUE(ctrl.get_bounds());
            ASSERT_TRUE(corner->get_bounds());
            EXPECT_TRUE(ctrl.get_bounds()->contains(*old->get_bounds()));
            auto const edge = Geom::Point(old->get_bounds()->min().x() + .25, old->get_bounds()->midpoint().y());
            EXPECT_TRUE(old->contains(edge));
            EXPECT_FALSE(corner->contains(edge));
            EXPECT_TRUE(ctrl.contains(edge));
        }
        desktop->getSelection()->clear();
    }
}

TEST(TypeUnits, ConvertingBothSelectorsDoesNotEditTheText)
{
    if (g_strcmp0(g_getenv("INKSCAPE_TEST_GUI"), "1")) GTEST_SKIP();
    if (!Application::exists()) Application::create(false);
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    constexpr auto path = "/options/font/unitType";
    prefs->setInt(path, SP_CSS_UNIT_PT);
    UI::Widget::FontSizeSelector toolbar, panel;
    toolbar.setSize(72);
    panel.setSize(36);
    int edits = 0;
    auto edited = [&](double, int) { ++edits; };
    toolbar.signal_size_changed().connect(edited);
    panel.signal_size_changed().connect(edited);

    // The toolbar and font panel share the same preference. A change in
    // Preferences or either selector must not be sent back as a size edit.
    prefs->setInt(path, SP_CSS_UNIT_MM);
    EXPECT_EQ(edits, 0);
    EXPECT_NEAR(toolbar.getSize(), 25.4, 1e-5);
    EXPECT_NEAR(panel.getSize(), 12.7, 1e-5);
    auto menu = dynamic_cast<UI::Widget::UnitMenu *>(toolbar.get_last_child());
    ASSERT_TRUE(menu);
    auto model = menu->get_model();
    for (guint i = 0; i < model->get_n_items(); ++i) {
        auto unit = std::dynamic_pointer_cast<Util::UnitObject>(model->get_object(i));
        if (unit && unit->unit.abbr == "in") {
            menu->set_selected(i);
            break;
        }
    }
    ASSERT_EQ(prefs->getInt(path), SP_CSS_UNIT_IN);
    EXPECT_EQ(panel.getUnit(), SP_CSS_UNIT_IN);
    EXPECT_NEAR(toolbar.getSize(), 1, 1e-5);
    EXPECT_NEAR(panel.getSize(), .5, 1e-5);
    EXPECT_EQ(edits, 0);
    toolbar.setSize(2);
    EXPECT_EQ(edits, 1);
    EXPECT_DOUBLE_EQ(toolbar.getSize(), 2);
}

TEST(TypeUnits, FontSizeCalculationsRespectUnitsAndRejectPartialEdits)
{
    if (g_strcmp0(g_getenv("INKSCAPE_TEST_GUI"), "1")) GTEST_SKIP();
    if (!Application::exists()) Application::create(false);
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/options/font/unitType", SP_CSS_UNIT_PT);
    prefs->setInt("/dialogs/textandfont/maxFontSize", 100);
    UI::Widget::FontSizeSelector toolbar, panel;
    int edits = 0;
    int last_unit = -1;
    auto edit = [](UI::Widget::FontSizeSelector &selector, char const *text, bool valid = true) {
        SCOPED_TRACE(text);
        auto combo = dynamic_cast<UI::Widget::NumberComboBox *>(selector.get_first_child());
        ASSERT_TRUE(combo);
        auto &spin = combo->get_entry();
        Gtk::Entry *editor = nullptr;
        for (auto child = spin.get_first_child(); child; child = child->get_next_sibling()) {
            editor = dynamic_cast<Gtk::Entry *>(child);
            if (editor) break;
        }
        ASSERT_TRUE(editor);
        editor->set_visible(true);
        editor->set_text(text);
        EXPECT_FALSE(editor->has_css_class("error"));
        g_signal_emit_by_name(editor->gobj(), "activate");
        EXPECT_EQ(editor->has_css_class("error"), !valid);
        if (valid) return;
        EXPECT_EQ(editor->get_text(), text);
        // Leaving the field retries the commit even after Enter rejected it.
        auto controllers = gtk_widget_observe_controllers(spin.gobj());
        for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            auto controller = g_list_model_get_item(controllers, i);
            if (GTK_IS_EVENT_CONTROLLER_FOCUS(controller)) g_signal_emit_by_name(controller, "leave");
            g_object_unref(controller);
        }
        g_object_unref(controllers);
    };
    for (auto selector : {&toolbar, &panel}) {
        selector->setSize(12.345678);
        selector->signal_size_changed().connect([&](double, int unit) { ++edits; last_unit = unit; });
        for (auto text : {"6*", "12 / 0", "2mmx", "25%", "-1", "0.0001", "2 in"}) {
            edit(*selector, text, false);
            EXPECT_EQ(selector->getSize(), 12.345678);
            EXPECT_EQ(edits, 0);
        }
    }
    edit(toolbar, "2mm");
    EXPECT_NEAR(toolbar.getSize(), 2 * 72. / 25.4, 1e-8);
    edit(panel, "1/8 in + 3 pt");
    EXPECT_NEAR(panel.getSize(), 12., 1e-8);
    EXPECT_EQ(last_unit, SP_CSS_UNIT_PT);
    prefs->setInt("/options/font/unitType", SP_CSS_UNIT_MM);
    EXPECT_EQ(edits, 2);
    edit(panel, "(1 in + 25.4) / 2");
    EXPECT_NEAR(panel.getSize(), 25.4, 1e-8);
    edit(toolbar, "2^3:2");
    EXPECT_EQ(toolbar.getSize(), 4.);
    edit(toolbar, "12/2");
    EXPECT_EQ(toolbar.getSize(), 6.);
    EXPECT_EQ(last_unit, SP_CSS_UNIT_MM);
    EXPECT_EQ(edits, 5);
}

} // namespace
} // namespace Inkscape
