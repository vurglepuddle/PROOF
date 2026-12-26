// SPDX-License-Identifier: GPL-2.0-or-later
// Render actual Direct Selection controls to memory. No window or pointer input.
#include <cstdint>
#include <cstring>
#include <gtest/gtest.h>
#include <gtkmm/init.h>

#include "desktop.h"
#include "display/control/canvas-item-group.h"
#include "document.h"
#include "inkscape.h"
#include "object/sp-item.h"
#include "preferences.h"
#include "selcue.h"
#include "selection.h"
#include "ui/knot/knot.h"
#include "ui/knot/knot-holder.h"
#include "ui/knot/knot-holder-entity.h"
#include "ui/shape-editor.h"
#include "ui/tools/node-tool.h"
#include "ui/widget/gtk-registry.h"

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
            "</g></svg>"));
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

TEST_F(TypeSelectionCues, InlineKnotMatchesCornerAndKeepsShaperHitArea)
{
    auto restore = Preferences::get()->temporaryPreferences();
    activate();
    auto nodes = dynamic_cast<UI::Tools::NodeTool *>(desktop->getTool());
    ASSERT_TRUE(nodes);
    for (auto id : {"point", "inline"}) {
        auto item = cast<SPItem>(doc->getObjectById(id));
        ASSERT_TRUE(item);
        desktop->getSelection()->set(item);
        auto const it = nodes->_shape_editors.find(item);
        ASSERT_NE(it, nodes->_shape_editors.end());
        auto const &holder = it->second->knotholder;
        ASSERT_TRUE(holder);
        // All holders also install two normally hidden filter controls.
        SPKnot *knot = nullptr;
        for (auto entity : holder->entity) {
            if (entity->knot->ctrl->get_name() != "CanvasItemCtrl:Knot:Text:inlinesize") continue;
            ASSERT_FALSE(knot);
            knot = entity->knot;
        }
        ASSERT_TRUE(knot);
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

} // namespace
} // namespace Inkscape
