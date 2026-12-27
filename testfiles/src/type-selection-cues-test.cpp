// SPDX-License-Identifier: GPL-2.0-or-later
// Render actual Direct Selection controls to memory. No window or pointer input.
#include <cstdint>
#include <cstring>
#include <optional>
#include <gtest/gtest.h>
#include <gtkmm/init.h>

#include "desktop.h"
#include "display/control/canvas-item-drawing.h"
#include "display/control/canvas-item-group.h"
#include "display/drawing.h"
#include "document.h"
#include "inkscape.h"
#include "object/sp-item.h"
#include "preferences.h"
#include "selcue.h"
#include "style.h"
#include "selection-chemistry.h"
#include "selection.h"
#include "ui/knot/knot.h"
#include "ui/knot/knot-holder.h"
#include "ui/knot/knot-holder-entity.h"
#include "ui/shape-editor.h"
#include "ui/tool/control-point-selection.h"
#include "ui/tools/node-tool.h"
#include "ui/widget/events/canvas-event.h"
#include "ui/widget/font-size-selector.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/unit-menu.h"
#include "util/scope_exit.h"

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
            if (!Application::exists()) Application::create(false);
            gtk_init();
            Gtk::init_gtkmm_internals();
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

} // namespace
} // namespace Inkscape
