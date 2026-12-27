// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Mesh previews follow their own resource without rebuilding the list.
 * GTK cases use INKSCAPE_TEST_GUI=1 and dispatch queued frames without opening windows.
 */

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtest/gtest.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/button.h>
#include <gtkmm/init.h>
#include <gtkmm/togglebutton.h>

#include "desktop.h"
#include "display/control/canvas-item-drawing.h"
#include "display/drawing.h"
#include "document.h"
#include "document-undo.h"
#include "extension/init.h"
#include "inkscape.h"
#include "object/sp-defs.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-root.h"
#include "object/sp-stop.h"
#include "preferences.h"
#include "selection.h"
#include "style.h"
#include "ui/toolbar/dropper-toolbar.h"
#include "ui/tools/dropper-tool.h"
#include "ui/util.h"
#include "ui/widget/events/canvas-event.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/mesh-editor.h"
#include "util/object-renderer.h"
#include "xml/document.h"
#include "xml/repr.h"

namespace Inkscape::UI::Widget {
namespace {

std::unique_ptr<SPDocument> mesh_document()
{
    std::string const svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="50">
      <defs>
        <meshgradient id="first" x="0" y="0" gradientUnits="userSpaceOnUse"><meshrow><meshpatch>
          <stop id="first-stop" path="l 40,0" style="stop-color:#ff0000"/>
          <stop path="l 0,40" style="stop-color:#00ff00"/>
          <stop path="l -40,0" style="stop-color:#0000ff"/>
          <stop path="l 0,-40" style="stop-color:#ffffff"/>
        </meshpatch></meshrow></meshgradient>
        <meshgradient id="second" x="50" y="0" gradientUnits="userSpaceOnUse"><meshrow><meshpatch>
          <stop id="second-stop" path="l 40,0" style="stop-color:#00ffff"/>
          <stop path="l 0,40" style="stop-color:#ff00ff"/>
          <stop path="l -40,0" style="stop-color:#ffff00"/>
          <stop path="l 0,-40" style="stop-color:#000000"/>
        </meshpatch></meshrow></meshgradient>
      </defs>
      <rect width="40" height="40" fill="url(#first)"/>
      <rect x="50" width="40" height="40" fill="url(#second)"/>
    </svg>)svg";
    auto document = SPDocument::createNewDocFromMem(svg);
    if (document) document->ensureUpToDate();
    return document;
}

void change_stop(SPDocument &document, char const *color)
{
    auto stop = document.getObjectById("first-stop");
    ASSERT_TRUE(stop);
    stop->getRepr()->setAttribute("style", (std::string("stop-color:") + color).c_str());
    document.ensureUpToDate();
}

std::vector<unsigned char> pixels(Glib::RefPtr<Gdk::Texture> const &image)
{
    std::vector<unsigned char> data(image->get_width() * image->get_height() * 4);
    image->download(data.data(), image->get_width() * 4);
    return data;
}

void pump()
{
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 500 && context->pending(); ++i) context->iteration(false);
}

class MeshPreviewDocumentTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!Application::exists()) Application::create(false);
        document = mesh_document();
        ASSERT_TRUE(document);
        first = cast<SPMeshGradient>(document->getObjectById("first"));
        second = cast<SPMeshGradient>(document->getObjectById("second"));
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
    }

    std::unique_ptr<SPDocument> document;
    SPMeshGradient *first = nullptr;
    SPMeshGradient *second = nullptr;
};

std::uint32_t sample(Cairo::RefPtr<Cairo::Surface> const &image, int x, int y)
{
    auto surface = image->cobj();
    cairo_surface_flush(surface);
    auto row = cairo_image_surface_get_data(surface) + y * cairo_image_surface_get_stride(surface);
    std::uint32_t pixel;
    std::memcpy(&pixel, row + 4 * x, sizeof(pixel)); // Native-endian ARGB32.
    return pixel;
}

TEST_F(MeshPreviewDocumentTest, AllFourPatchesFitAtBothScalesWithoutMovingTheMesh)
{
    // Green at top right, red in the middle, blue at bottom left.
    // Reflection exchanges left and right. The page position is immaterial.
    std::string const svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg">
      <defs><meshgradient id="mesh" x="5000" y="-70" gradientUnits="userSpaceOnUse"
          gradientTransform="matrix(-1 0 0 1 80 10)">
        <meshrow><meshpatch>
          <stop path="l 20,0"/><stop path="l 0,20"/>
          <stop path="l -20,0" style="stop-color:#ff0000"/><stop path="l 0,-20"/>
        </meshpatch><meshpatch>
          <stop path="l 20,0"/><stop path="l 0,20" style="stop-color:#00ff00"/><stop path="l -20,0"/>
        </meshpatch></meshrow>
        <meshrow><meshpatch>
          <stop path="l 0,20"/><stop path="l -20,0"/><stop path="l 0,-20" style="stop-color:#0000ff"/>
        </meshpatch><meshpatch>
          <stop path="l 0,20"/><stop path="l -20,0"/>
        </meshpatch></meshrow>
      </meshgradient></defs></svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto mesh = cast<SPMeshGradient>(doc->getObjectById("mesh"));
    ASSERT_TRUE(mesh);
    auto xml = sp_repr_save_buf(doc->getReprDoc());
    object_renderer renderer;
    for (int scale : {1, 2}) {
        SCOPED_TRACE(scale);
        auto image = renderer.render(*mesh, 30, 30, scale);
        ASSERT_TRUE(image);
        ASSERT_EQ(cairo_image_surface_get_width(image->cobj()), 30 * scale);
        ASSERT_EQ(cairo_image_surface_get_height(image->cobj()), 30 * scale);
        auto primary = [&](int x, int y, unsigned shift) {
            auto pixel = sample(image, x * scale, y * scale);
            EXPECT_EQ(pixel >> 24, 255u);
            // Interior samples include the neighbouring corners. Check the
            // dominant channel and its contrast with both other channels.
            auto const strongest = (pixel >> shift) & 255;
            EXPECT_GT(strongest, 155u);
            for (unsigned channel : {0u, 8u, 16u}) {
                if (channel == shift) continue;
                auto const other = (pixel >> channel) & 255;
                EXPECT_GT(strongest, other + 100u);
            }
        };
        primary(2, 2, 8);
        primary(15, 15, 16);
        primary(27, 27, 0);
        ASSERT_EQ(mesh->array.nodes.size(), 7u);
        EXPECT_EQ(mesh->array.nodes.front().front()->p, Geom::Point(5000, -70));
        EXPECT_EQ(mesh->array.nodes.back().back()->p, Geom::Point(5040, -30));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
    }
}

TEST_F(MeshPreviewDocumentTest, TransparentAndSingularMeshesShowTheCheckerboard)
{
    for (auto &row : first->children) {
        for (auto &patch : row.children) {
            for (auto &stop : patch.children) {
                if (is<SPStop>(&stop)) stop.getRepr()->setAttribute("style", "stop-color:red;stop-opacity:0");
            }
        }
    }
    second->getRepr()->setAttribute("gradientTransform", "scale(0 1)");
    document->ensureUpToDate();
    object_renderer renderer;
    for (auto mesh : {first, second}) {
        auto image = renderer.render(*mesh, 30, 30, 2);
        ASSERT_TRUE(image);
        auto a = sample(image, 4, 4), b = sample(image, 12, 4);
        EXPECT_EQ(a >> 24, 255u);
        EXPECT_EQ(b >> 24, 255u);
        EXPECT_GT(std::abs(int(a & 255) - int(b & 255)), 30);
        EXPECT_EQ(sample(image, 4, 4), sample(image, 12, 12));
        EXPECT_NE(sample(image, 0, 4), sample(image, 1, 4));
        EXPECT_EQ(sample(image, 1, 4), a);
    }
}

TEST_F(MeshPreviewDocumentTest, StopChangeNotifiesItsMeshAndDefsSeparately)
{
    unsigned first_flags = 0, second_flags = 0, defs_flags = 0;
    sigc::scoped_connection a = first->connectModified([&](SPObject *object, unsigned flags) {
        EXPECT_EQ(object, first);
        first_flags |= flags;
    });
    sigc::scoped_connection b = second->connectModified([&](SPObject*, unsigned flags) { second_flags |= flags; });
    sigc::scoped_connection defs = document->getDefs()->connectModified([&](SPObject *object, unsigned flags) {
        EXPECT_EQ(object, document->getDefs());
        EXPECT_FALSE(cast<SPMeshGradient>(object));
        defs_flags |= flags;
    });

    change_stop(*document, "#0000ff");
    EXPECT_TRUE(first_flags & SP_OBJECT_CHILD_MODIFIED_FLAG);
    EXPECT_EQ(second_flags, 0u);
    EXPECT_TRUE(defs_flags & SP_OBJECT_CHILD_MODIFIED_FLAG);
}

TEST_F(MeshPreviewDocumentTest, GeometryAndRootChangesNotifyOnlyTheirMesh)
{
    unsigned first_flags = 0, second_flags = 0;
    sigc::scoped_connection a = first->connectModified([&](SPObject*, unsigned flags) { first_flags |= flags; });
    sigc::scoped_connection b = second->connectModified([&](SPObject*, unsigned flags) { second_flags |= flags; });

    document->getObjectById("first-stop")->getRepr()->setAttribute("path", "C 10,-20 30,-20 40,0");
    document->ensureUpToDate();
    EXPECT_TRUE(first_flags & SP_OBJECT_CHILD_MODIFIED_FLAG);
    EXPECT_EQ(second_flags, 0u);
    first_flags = 0;
    first->getRepr()->setAttribute("x", "5");
    document->ensureUpToDate();
    EXPECT_TRUE(first_flags & SP_OBJECT_MODIFIED_FLAG);
    EXPECT_EQ(second_flags, 0u);
}

} // namespace

class MeshEditorTest : public MeshPreviewDocumentTest
{
protected:
    void SetUp() override
    {
        auto gui = std::getenv("INKSCAPE_TEST_GUI");
        if (!gui || std::string(gui) != "1") {
            GTEST_SKIP() << "GTK widget test: set INKSCAPE_TEST_GUI=1 (no windows are opened)";
        }
        if (!Application::exists()) Application::create(false);
        static bool const initialized = [] {
            gtk_init();
            Gtk::init_gtkmm_internals();
            register_all();
            Extension::init();
            return true;
        }();
        (void)initialized;
        MeshPreviewDocumentTest::SetUp();
    }

    // A real frame clock needs a mapped native surface. Dispatch the queued work explicitly
    // so these tests exercise the tick's update path without showing a window.
    static bool frame(MeshEditor &editor)
    {
        if (!editor._tick_callback) return false;
        editor.remove_tick_callback(editor._tick_callback);
        editor._tick_callback = 0;
        editor.update();
        return true;
    }

    static auto store(MeshEditor &editor) { return editor._store; }
    static auto selection(MeshEditor &editor) { return editor._selection_model; }
    static auto scroll(MeshEditor &editor) { return editor._scroll.get_vadjustment(); }
    static auto pending(MeshEditor &editor) { return editor._tick_callback; }
    static auto dirty(MeshEditor &editor) { return editor._dirty_meshes.size(); }
    static auto connections(MeshEditor &editor) { return editor._mesh_connections.size(); }
};

TEST_F(MeshEditorTest, EditOnCanvasRequestsEditingWithoutChangingPaint)
{
    MeshEditor editor;
    editor.set_document(document.get());
    editor.select_mesh(second);
    ASSERT_TRUE(frame(editor));
    unsigned edits = 0, changes = 0;
    editor.signal_edit().connect([&] { ++edits; });
    editor.signal_changed().connect([&](auto) { ++changes; });
    auto xml = sp_repr_save_buf(document->getReprDoc());
    auto button = dynamic_cast<Gtk::Button*>(editor.get_last_child());
    ASSERT_TRUE(button);
    g_signal_emit_by_name(button->gobj(), "clicked");
    EXPECT_EQ(edits, 1u);
    EXPECT_EQ(changes, 0u);
    EXPECT_EQ(editor.get_selected_mesh(), second);
    EXPECT_EQ(sp_repr_save_buf(document->getReprDoc()), xml);
}

TEST_F(MeshEditorTest, ChangedMeshAloneRefreshesAndKeepsSelectionAndScroll)
{
    MeshEditor editor;
    unsigned selection_changes = 0, model_changes = 0;
    editor.signal_changed().connect([&](auto) { ++selection_changes; });
    editor.set_document(document.get());
    editor.select_mesh(second);
    ASSERT_TRUE(frame(editor));
    ASSERT_EQ(editor.get_selected_mesh(), second);
    auto list = store(editor);
    auto row0 = list->get_object(0), row1 = list->get_object(1);
    sigc::scoped_connection changes = list->signal_items_changed().connect([&](auto, auto, auto) { ++model_changes; });
    scroll(editor)->configure(75, 0, 400, 1, 10, 100);
    auto old_first = editor.get_preview(first), old_second = editor.get_preview(second);
    ASSERT_TRUE(old_first);
    ASSERT_TRUE(old_second);
    auto before_pixels = pixels(old_first);

    change_stop(*document, "#0000ff");
    auto xml = sp_repr_save_buf(document->getReprDoc());
    EXPECT_EQ(editor.get_preview(first), old_first);
    ASSERT_TRUE(frame(editor));
    EXPECT_NE(editor.get_preview(first), old_first);
    EXPECT_NE(pixels(editor.get_preview(first)), before_pixels);
    EXPECT_EQ(editor.get_preview(second), old_second);
    EXPECT_EQ(store(editor), list);
    EXPECT_EQ(list->get_object(0), row0);
    EXPECT_EQ(list->get_object(1), row1);
    EXPECT_EQ(model_changes, 0u);
    EXPECT_EQ(selection_changes, 0u);
    EXPECT_EQ(editor.get_selected_mesh(), second);
    EXPECT_DOUBLE_EQ(scroll(editor)->get_value(), 75);
    EXPECT_EQ(sp_repr_save_buf(document->getReprDoc()), xml);
}

TEST_F(MeshEditorTest, TwoListsRefreshTheirOwnChangedPreview)
{
    MeshEditor dock, sidebar;
    dock.set_document(document.get());
    ASSERT_TRUE(frame(dock));
    change_stop(*document, "#0000ff");
    sidebar.set_document(document.get());
    ASSERT_TRUE(frame(sidebar));
    auto old_dock = dock.get_preview(first), old_sidebar = sidebar.get_preview(first);
    EXPECT_NE(pixels(old_dock), pixels(old_sidebar));
    ASSERT_TRUE(frame(dock));
    EXPECT_EQ(pixels(dock.get_preview(first)), pixels(old_sidebar));
    auto dock_other = dock.get_preview(second), sidebar_other = sidebar.get_preview(second);

    change_stop(*document, "#ffffff");
    ASSERT_TRUE(frame(dock));
    ASSERT_TRUE(frame(sidebar));
    EXPECT_NE(sidebar.get_preview(first), old_sidebar);
    EXPECT_EQ(pixels(dock.get_preview(first)), pixels(sidebar.get_preview(first)));
    EXPECT_EQ(dock.get_preview(second), dock_other);
    EXPECT_EQ(sidebar.get_preview(second), sidebar_other);

    auto before = pixels(dock.get_preview(first));
    ASSERT_FALSE(first->array.nodes.empty());
    ASSERT_FALSE(first->array.nodes.back().empty());
    auto bottom = first->array.nodes.back().back()->stop;
    ASSERT_TRUE(bottom);
    bottom->getRepr()->setAttribute("style", "stop-color:#ff00ff");
    document->ensureUpToDate();
    ASSERT_TRUE(frame(dock));
    ASSERT_TRUE(frame(sidebar));
    EXPECT_NE(pixels(dock.get_preview(first)), before);
    EXPECT_EQ(pixels(dock.get_preview(first)), pixels(sidebar.get_preview(first)));
    EXPECT_EQ(dock.get_preview(second), dock_other);
    EXPECT_EQ(sidebar.get_preview(second), sidebar_other);
}

TEST_F(MeshEditorTest, BurstCoalescesIntoOneQueuedFrame)
{
    MeshEditor editor;
    editor.set_document(document.get());
    ASSERT_TRUE(frame(editor));
    auto image = editor.get_preview(first);
    change_stop(*document, "#0000ff");
    auto tick = pending(editor);
    ASSERT_NE(tick, 0u);
    for (auto color : {"#00ffff", "#ff00ff", "#ffffff"}) {
        change_stop(*document, color);
        EXPECT_EQ(pending(editor), tick);
        EXPECT_EQ(dirty(editor), 1u);
        EXPECT_EQ(editor.get_preview(first), image);
    }
    ASSERT_TRUE(frame(editor));
    EXPECT_NE(editor.get_preview(first), image);
    EXPECT_EQ(dirty(editor), 0u);
    EXPECT_FALSE(frame(editor));
}

TEST_F(MeshEditorTest, HiddenChangesWaitForTheNextFrame)
{
    MeshEditor editor;
    editor.set_document(document.get());
    EXPECT_FALSE(editor.get_mapped());
    pump();
    EXPECT_FALSE(editor.get_preview(first));
    change_stop(*document, "#0000ff");
    ASSERT_TRUE(frame(editor));
    auto image = editor.get_preview(first);

    change_stop(*document, "#ffffff");
    pump();
    EXPECT_EQ(editor.get_preview(first), image);
    EXPECT_EQ(dirty(editor), 1u);
    EXPECT_NE(pending(editor), 0u);
    ASSERT_TRUE(frame(editor));
    EXPECT_NE(editor.get_preview(first), image);
}

TEST_F(MeshEditorTest, GeometryAndRootChangesRefreshOnlyTheirPreview)
{
    MeshEditor editor;
    editor.set_document(document.get());
    ASSERT_TRUE(frame(editor));
    auto image = editor.get_preview(first), other = editor.get_preview(second);
    document->getObjectById("first-stop")->getRepr()->setAttribute("path", "C 10,-20 30,-20 40,0");
    document->ensureUpToDate();
    ASSERT_TRUE(frame(editor));
    EXPECT_NE(editor.get_preview(first), image);
    EXPECT_EQ(editor.get_preview(second), other);
    image = editor.get_preview(first);
    first->getRepr()->setAttribute("x", "5");
    document->ensureUpToDate();
    ASSERT_TRUE(frame(editor));
    EXPECT_NE(editor.get_preview(first), image);
    EXPECT_EQ(editor.get_preview(second), other);
}

TEST_F(MeshEditorTest, ResourceRebuildKeepsUserSelectionAndReconnectsOnce)
{
    MeshEditor editor;
    editor.set_document(document.get());
    ASSERT_TRUE(frame(editor));
    for (unsigned i = 0; i < store(editor)->get_n_items(); ++i) {
        selection(editor)->set_selected(i);
        if (editor.get_selected_mesh() == second) break;
    }
    ASSERT_EQ(editor.get_selected_mesh(), second);
    unsigned changes = 0;
    editor.signal_changed().connect([&](auto) { ++changes; });
    auto copy = second->getRepr()->duplicate(document->getReprDoc());
    copy->setAttribute("id", "third");
    copy->firstChild()->firstChild()->firstChild()->setAttribute("id", "third-stop");
    document->getDefs()->getRepr()->appendChild(copy);
    GC::release(copy);
    document->ensureUpToDate();
    ASSERT_TRUE(frame(editor));
    EXPECT_EQ(store(editor)->get_n_items(), 3u);
    EXPECT_EQ(connections(editor), 6u);
    EXPECT_EQ(editor.get_selected_mesh(), second);
    EXPECT_EQ(changes, 0u);
    change_stop(*document, "#0000ff");
    EXPECT_EQ(dirty(editor), 1u);
    ASSERT_TRUE(frame(editor));
    EXPECT_EQ(connections(editor), 6u);
}

TEST_F(MeshEditorTest, DocumentSwitchDropsOldConnectionsAndDirtyWork)
{
    MeshEditor editor;
    editor.set_document(document.get());
    ASSERT_TRUE(frame(editor));
    change_stop(*document, "#0000ff");
    auto other = mesh_document();
    ASSERT_TRUE(other);
    editor.set_document(other.get());
    EXPECT_EQ(dirty(editor), 0u);
    EXPECT_EQ(connections(editor), 0u);
    EXPECT_FALSE(editor.get_preview(first));
    ASSERT_TRUE(frame(editor));
    change_stop(*document, "#ffffff");
    EXPECT_EQ(pending(editor), 0u);
    change_stop(*other, "#00ffff");
    EXPECT_NE(pending(editor), 0u);
    editor.set_document(nullptr);
    EXPECT_EQ(pending(editor), 0u);
    EXPECT_EQ(connections(editor), 0u);
    EXPECT_EQ(store(editor)->get_n_items(), 0u);
    change_stop(*other, "#ffffff");
    EXPECT_EQ(pending(editor), 0u);
}

TEST_F(MeshEditorTest, RemovingDirtyMeshRebuildsWithoutRenderingReleasedObject)
{
    MeshEditor editor;
    editor.set_document(document.get());
    editor.select_mesh(second);
    ASSERT_TRUE(frame(editor));
    change_stop(*document, "#0000ff");
    first->deleteObject();
    first = nullptr;
    document->ensureUpToDate();
    EXPECT_EQ(dirty(editor), 0u);
    ASSERT_TRUE(frame(editor));
    EXPECT_EQ(store(editor)->get_n_items(), 1u);
    EXPECT_EQ(connections(editor), 2u);
    EXPECT_EQ(editor.get_selected_mesh(), second);
    EXPECT_TRUE(editor.get_preview(second));
}

TEST_F(MeshEditorTest, DocumentReleaseClearsPendingWork)
{
    MeshEditor editor;
    auto other = mesh_document();
    ASSERT_TRUE(other);
    editor.set_document(other.get());
    ASSERT_TRUE(frame(editor));
    change_stop(*other, "#0000ff");
    other.reset();
    EXPECT_EQ(pending(editor), 0u);
    EXPECT_EQ(connections(editor), 0u);
    EXPECT_EQ(store(editor)->get_n_items(), 0u);
    EXPECT_FALSE(editor.get_selected_mesh());
}

TEST_F(MeshEditorTest, EditorDestructionDisconnectsPendingWork)
{
    auto editor = std::make_unique<MeshEditor>();
    editor->set_document(document.get());
    ASSERT_TRUE(frame(*editor));
    change_stop(*document, "#0000ff");
    EXPECT_NE(pending(*editor), 0u);
    editor.reset();
    change_stop(*document, "#ffffff");
    pump();
}

// Dispatch directly to the active tool on an in-memory desktop. No window or pointer input.
class MeshDropperTest : public MeshEditorTest
{
protected:
    void activate(bool enabled)
    {
        auto prefs = Preferences::get();
        prefs->setBool("/tools/dropper/copymesh", enabled);
        prefs->setBool("/tools/dropper/gradientdrag", false);
        prefs->setInt("/options/dragtolerance/value", 4);
        // An opaque target under both meshes must not make a transparent mesh pickable.
        auto rect = document->getReprDoc()->createElement("svg:rect");
        rect->setAttribute("id", "paper");
        rect->setAttribute("width", "100");
        rect->setAttribute("height", "50");
        rect->setAttribute("fill", "#010203");
        document->getRoot()->getRepr()->addChild(rect, nullptr);
        GC::release(rect);
        document->ensureUpToDate();
        DocumentUndo::done(document.get(), RC_("Undo", "Add rectangle"), "");
        desktop = std::make_unique<SPDesktop>(document->getNamedView());
        INKSCAPE.add_desktop(desktop.get());
        desktop->setTool("/tools/dropper");
        tool = desktop->getTool();
        ASSERT_TRUE(dynamic_cast<Tools::DropperTool *>(tool));
        desktop->getCanvasDrawing()->get_drawing()->update();
        source = desktop->getItemAtPoint(point, true);
        other = desktop->getItemAtPoint({70, 20}, true);
        paper = cast<SPItem>(document->getObjectById("paper"));
        ASSERT_TRUE(source && other && paper);
        ASSERT_EQ(source->style->getFillPaintServer(), first);
        ASSERT_EQ(other->style->getFillPaintServer(), second);
        desktop->getSelection()->set(paper);
    }

    void TearDown() override
    {
        if (desktop) INKSCAPE.remove_desktop(desktop.get());
    }

    void click(unsigned modifiers = 0, double distance = 0)
    {
        document->ensureUpToDate();
        desktop->getCanvasDrawing()->get_drawing()->update();
        MotionEvent move;
        move.pos = point;
        move.modifiers = modifiers;
        ASSERT_TRUE(tool->root_handler(move));
        ButtonPressEvent press;
        press.button = 1;
        press.modifiers = modifiers;
        press.pos = point;
        ASSERT_TRUE(tool->root_handler(press));
        if (distance) {
            move.modifiers |= GDK_BUTTON1_MASK;
            move.pos += Geom::Point(distance, 0);
            ASSERT_TRUE(tool->root_handler(move));
            move.pos = point;
            tool->root_handler(move);
        }
        ButtonReleaseEvent release;
        release.button = 1;
        release.modifiers = modifiers | GDK_BUTTON1_MASK;
        release.pos = point;
        ASSERT_TRUE(tool->root_handler(release));
        document->ensureUpToDate();
    }

    std::unique_ptr<SPDesktop> desktop;
    Tools::ToolBase *tool = nullptr;
    SPItem *paper = nullptr;
    SPItem *source = nullptr;
    SPItem *other = nullptr;
    Geom::Point point{20, 20};
};

TEST_F(MeshDropperTest, CopiesSelectedFillsTogetherAndUndoesOnce)
{
    auto restore = Preferences::get()->temporaryPreferences();
    ASSERT_NO_FATAL_FAILURE(activate(false));
    UI::Toolbar::DropperToolbar toolbar;
    toolbar.setDesktop(desktop.get());
    auto toggle = dynamic_cast<Gtk::ToggleButton *>(UI::find_widget_by_name(toolbar, "DropperCopyMesh", false));
    ASSERT_TRUE(toggle && toggle->get_focusable() && !toggle->get_label().empty());
    EXPECT_FALSE(toggle->get_active());
    toggle->set_active(true);
    ASSERT_TRUE(Preferences::get()->getBool("/tools/dropper/copymesh"));
    source->setAttribute("stroke", "#00ff00"); // The interior still has a visible mesh.
    other->setAttribute("fill", "#334466");
    DocumentUndo::done(document.get(), RC_("Undo", "Set stroke"), "");
    auto selection = desktop->getSelection();
    selection->setList(std::vector<SPItem *>{paper, other});
    auto const before = selection->items_vector();
    ASSERT_NO_FATAL_FAILURE(click());
    EXPECT_EQ(selection->items_vector(), before);
    auto a = cast<SPMeshGradient>(paper->style->getFillPaintServer());
    auto b = cast<SPMeshGradient>(other->style->getFillPaintServer());
    ASSERT_TRUE(a && b && a != b && a != first && b != first && b != second);
    EXPECT_EQ(source->style->getFillPaintServer(), first);
    ASSERT_TRUE(DocumentUndo::undo(document.get()));
    document->ensureUpToDate();
    EXPECT_TRUE(paper->style->fill.isColor());
    ASSERT_TRUE(other->style->fill.isColor());
    EXPECT_EQ(other->style->fill.getColor().toRGBA() >> 8, 0x334466u);
    EXPECT_EQ(source->style->getFillPaintServer(), first);
    Preferences::get()->setBool("/tools/dropper/copymesh", false);
    EXPECT_FALSE(toggle->get_active());
}

TEST_F(MeshDropperTest, RejectsSelfLockedAndTransparentHits)
{
    auto restore = Preferences::get()->temporaryPreferences();
    ASSERT_NO_FATAL_FAILURE(activate(true));
    auto selection = desktop->getSelection();
    auto unchanged = [&] {
        document->ensureUpToDate();
        auto const objects = selection->items_vector();
        auto const before = sp_repr_save_buf(document->getReprDoc()).raw();
        ASSERT_NO_FATAL_FAILURE(click());
        EXPECT_EQ(selection->items_vector(), objects);
        EXPECT_EQ(sp_repr_save_buf(document->getReprDoc()).raw(), before);
    };
    selection->setList(std::vector<SPItem *>{paper, source});
    unchanged();
    // One existing mesh blocks even a different source and protects every
    // other target in the selection from a partial paste.
    selection->setList(std::vector<SPItem *>{paper, other});
    unchanged();
    selection->set(paper);
    source->setLocked(true);
    unchanged();
    source->setLocked(false);
    source->setAttribute("opacity", "0");
    unchanged();
    source->setAttribute("opacity", "1");
    first->ensureArray();
    ASSERT_EQ(first->array.corners.size(), 4u);
    for (auto &row : first->children) {
        for (auto &patch : row.children) {
            for (auto &stop : patch.children) stop.setAttribute("style", "stop-color:#ff0000;stop-opacity:0");
        }
    }
    unchanged();
    // An opaque stroke over the transparent interior is not a mesh hit.
    source->setAttribute("stroke", "#00ff00");
    source->setAttribute("stroke-width", "8");
    point = {2, 20};
    document->ensureUpToDate();
    auto drawing = desktop->getCanvasDrawing()->get_drawing();
    drawing->update();
    ASSERT_EQ(drawing->averageColor(Geom::IntRect::from_xywh(2, 20, 1, 1)).toRGBA() >> 8, 0x00ff00u);
    unchanged();
    point = {96, 20}; // Plain color hit while mesh mode is on.
    unchanged();
}

TEST_F(MeshDropperTest, SmallMovementsKeepMeshClickProtection)
{
    auto restore = Preferences::get()->temporaryPreferences();
    ASSERT_NO_FATAL_FAILURE(activate(true));
    auto selection = desktop->getSelection();
    selection->setList(std::vector<SPItem *>{paper, other});
    auto const before = sp_repr_save_buf(document->getReprDoc()).raw();
    ASSERT_NO_FATAL_FAILURE(click(0, 1));
    ASSERT_EQ(sp_repr_save_buf(document->getReprDoc()).raw(), before);
    EXPECT_EQ(other->style->getFillPaintServer(), second);

    selection->set(paper);
    ASSERT_NO_FATAL_FAILURE(click(0, 3));
    auto copy = cast<SPMeshGradient>(paper->style->getFillPaintServer());
    ASSERT_TRUE(copy && copy != first);
    ASSERT_TRUE(DocumentUndo::undo(document.get()));
    document->ensureUpToDate();
    selection->set(paper);
    ASSERT_TRUE(paper->style->fill.isColor());
    auto const original = paper->style->fill.getColor().toRGBA();
    // Reaching the threshold still averages, even when released at the origin.
    ASSERT_NO_FATAL_FAILURE(click(0, 4));
    ASSERT_TRUE(paper->style->fill.isColor());
    EXPECT_NE(paper->style->fill.getColor().toRGBA(), original);
}

TEST_F(MeshDropperTest, ColorGesturesStillSample)
{
    auto restore = Preferences::get()->temporaryPreferences();
    ASSERT_NO_FATAL_FAILURE(activate(false));
    auto dropper = dynamic_cast<Tools::DropperTool *>(tool);
    ASSERT_TRUE(dropper);
    auto const original = paper->style->fill.getColor().toRGBA();
    ASSERT_NO_FATAL_FAILURE(click());
    ASSERT_TRUE(paper->style->fill.isColor());
    EXPECT_NE(paper->style->fill.getColor().toRGBA(), original);
    Preferences::get()->setBool("/tools/dropper/copymesh", true);
    ASSERT_NO_FATAL_FAILURE(click(GDK_SHIFT_MASK));
    EXPECT_TRUE(paper->style->stroke.isColor());
    ASSERT_NO_FATAL_FAILURE(click(GDK_ALT_MASK));
    ASSERT_TRUE(paper->style->fill.isColor());
    auto const inverse = paper->style->fill.getColor().toRGBA();
    ASSERT_NO_FATAL_FAILURE(click(0, 6)); // Average, then return to the press point.
    ASSERT_TRUE(paper->style->fill.isColor());
    EXPECT_NE(paper->style->fill.getColor().toRGBA(), inverse);
    EXPECT_TRUE(dropper->get_color(false, true)); // The color used by Ctrl+C remains available.
    bool sampled = false;
    dropper->onetimepick_signal.connect([&](Colors::Color const &) { sampled = true; });
    auto const before = sp_repr_save_buf(document->getReprDoc()).raw();
    ASSERT_NO_FATAL_FAILURE(click());
    EXPECT_TRUE(sampled);
    EXPECT_EQ(sp_repr_save_buf(document->getReprDoc()).raw(), before);
}

TEST_F(MeshDropperTest, ReverseClickKeepsTheSelectionAndDropsAColor)
{
    auto restore = Preferences::get()->temporaryPreferences();
    ASSERT_NO_FATAL_FAILURE(activate(true));
    auto const original = paper->style->fill.getColor().toRGBA();
    ASSERT_NO_FATAL_FAILURE(click(GDK_CONTROL_MASK));
    EXPECT_EQ(desktop->getSelection()->singleItem(), paper);
    ASSERT_TRUE(source->style->fill.isColor());
    EXPECT_EQ(source->style->fill.getColor().toRGBA(), original);
    EXPECT_EQ(paper->style->fill.getColor().toRGBA(), original);
}

} // namespace Inkscape::UI::Widget
