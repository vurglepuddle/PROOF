// SPDX-License-Identifier: GPL-2.0-or-later
/** @file A docked Links panel with a synthetic chooser. No desktop input or file dialogs. */

#include <cstdlib>
#include <string>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtest/gtest.h>
#include <gtkmm/init.h>
#include <gtkmm/listboxrow.h>

#include "desktop.h"
#include "document.h"
#include "document-undo.h"
#include "inkscape-application.h"
#include "inkscape.h"
#include "object/sp-image.h"
#include "object/sp-namedview.h"
#include "selection.h"
#include "ui/dialog/links.h"
#include "ui/widget/gtk-registry.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace Inkscape::UI::Dialog {
namespace {

void pump()
{
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
}

template <typename T> T *child(Gtk::Widget &parent)
{
    if (auto *found = dynamic_cast<T *>(&parent)) return found;
    for (auto *w = parent.get_first_child(); w; w = w->get_next_sibling()) {
        if (auto *found = child<T>(*w)) return found;
    }
    return nullptr;
}

class LinksPanelTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (g_strcmp0(std::getenv("INKSCAPE_TEST_GUI"), "1")) GTEST_SKIP() << "GTK widget check";
        static bool const ready = [] {
            if (!Application::exists()) Application::create(false);
            gtk_init();
            Gtk::init_gtkmm_internals();
            // The desktop queries tool shortcuts. Keep the test application
            // local to this process, without registering with another editor.
            g_setenv("INKSCAPE_APP_ID_TAG", "LinksPanelTest", true);
            static InkscapeApplication application;
            UI::Widget::register_all();
            return true;
        }();
        (void)ready;

        auto *dir = g_dir_make_tmp("proof-panel-XXXXXX", nullptr);
        ASSERT_TRUE(dir);
        folder = dir;
        g_free(dir);
        source = folder + "/one.png";
        replacement = folder + "/two.png";
        // A second missing link with a neighbour by that name must stay missing on a manual relink.
        auto const png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==";
        gsize size = 0;
        auto *bytes = g_base64_decode(png, &size);
        auto release = scope_exit([&] { g_free(bytes); });
        for (auto const &file : {source, replacement}) {
            ASSERT_TRUE(g_file_set_contents(file.c_str(), reinterpret_cast<char const *>(bytes), size, nullptr));
        }
        auto *uri = g_filename_to_uri(source.c_str(), nullptr, nullptr);
        ASSERT_TRUE(uri);
        std::string const link = uri;
        g_free(uri);
        svg = "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='100'>"
              "<image id='a' width='20' height='20' href='" + link + "'/>"
              "<image id='b' width='20' height='20' href='" + link + ".lost'/>"
              "<image id='c' width='20' height='20' href='" + link + "'/>"
              "<image id='d' width='20' height='20' href='" + link + ".lost/one.png'/>"
              "<use id='copy' href='#a'/>"
              "<g display='none'><image id='hidden' width='20' height='20' href='" + link + "'/></g>"
              "<image id='data' width='20' height='20' href='data:image/png;base64," + png + "'/></svg>";
        doc = SPDocument::createNewDocFromMem(svg);
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::done(doc.get(), RC_("Undo", "Prepare pictures"), "");
        doc->setModifiedSinceSave(false);
    }

    void TearDown() override
    {
        doc.reset();
        if (!source.empty()) g_remove(source.c_str());
        if (!replacement.empty()) g_remove(replacement.c_str());
        if (!folder.empty()) g_rmdir(folder.c_str());
    }

    std::unique_ptr<SPDocument> doc;
    std::string folder, source, replacement, svg;
};

TEST_F(LinksPanelTest, ListSelectFilterCancelRelinkAndUndo)
{
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    std::string answer;
    LinksPanel panel([&](auto, auto const &) { return answer; });
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();

    auto *list = child<Gtk::ListBox>(panel);
    auto *missing = child<Gtk::CheckButton>(panel);
    auto *go = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_first_child());
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(list && missing && go && relink);
    ASSERT_TRUE(list->get_row_at_index(5));
    EXPECT_FALSE(list->get_row_at_index(6));
    auto *selection = desktop.getSelection();
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto click = [](auto *button) { g_signal_emit_by_name(button->gobj(), "clicked"); pump(); };
    auto select = [&](int i) { list->select_row(*list->get_row_at_index(i)); };

    select(2);
    EXPECT_TRUE(selection->isEmpty());
    click(go);
    EXPECT_EQ(selection->singleItem(), doc->getObjectById("c"));
    selection->set(doc->getObjectById("a"));
    pump();
    EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(0));
    select(4);
    EXPECT_FALSE(relink->get_sensitive());
    click(go);
    EXPECT_EQ(selection->singleItem(), doc->getObjectById("copy"));
    select(5);
    EXPECT_FALSE(go->get_sensitive());
    EXPECT_FALSE(relink->get_sensitive());

    missing->set_active(true);
    EXPECT_FALSE(list->get_row_at_index(0)->get_visible());
    EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(1));
    EXPECT_TRUE(list->get_row_at_index(3)->get_visible());
    ASSERT_TRUE(relink->get_sensitive());
    click(relink); // Cancel.
    answer = folder + "/unreadable.png";
    click(relink);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());

    answer = replacement;
    click(relink);
    EXPECT_FALSE(list->get_row_at_index(1)->get_visible());
    EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(3));
    ASSERT_EQ(sp_images_missing(doc.get()).size(), 1u);
    EXPECT_EQ(sp_images_missing(doc.get()).front(), doc->getObjectById("d"));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    pump();
    EXPECT_TRUE(list->get_row_at_index(1)->get_visible());
    EXPECT_EQ(sp_images_missing(doc.get()).size(), 2u);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    pump();
    EXPECT_FALSE(list->get_row_at_index(1)->get_visible());

    // Replacing a healthy placement must leave a separate use of that filename alone.
    missing->set_active(false);
    select(2);
    click(relink);
    auto const file = [&](char const *id) { return cast<SPImage>(doc->getObjectById(id))->linkedFile(); };
    EXPECT_NE(file("a"), file("c"));
    EXPECT_EQ(file("b"), file("c"));
    EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(2));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    pump();
    EXPECT_EQ(file("a"), file("c"));
    EXPECT_EQ(sp_images_missing(doc.get()).size(), 1u);
}

TEST_F(LinksPanelTest, SwitchingDocumentsDuringRelinkCannotRetargetIt)
{
    auto other = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(other);
    other->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    bool picked = false;
    LinksPanel panel([&](auto, auto const &) {
        picked = true;
        desktop.setDocument(other.get());
        return replacement;
    });
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(relink && relink->get_sensitive());
    auto const first = sp_repr_save_buf(doc->getReprDoc());
    auto const second = sp_repr_save_buf(other->getReprDoc());
    g_signal_emit_by_name(relink->gobj(), "clicked");
    pump();
    EXPECT_TRUE(picked);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), first);
    EXPECT_EQ(sp_repr_save_buf(other->getReprDoc()), second);
    auto *list = child<Gtk::ListBox>(panel);
    ASSERT_TRUE(list && list->get_row_at_index(2));
    list->select_row(*list->get_row_at_index(2));
    auto *go = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_first_child());
    ASSERT_TRUE(go && go->get_sensitive());
    g_signal_emit_by_name(go->gobj(), "clicked");
    EXPECT_EQ(desktop.getSelection()->singleItem(), other->getObjectById("c"));
}

TEST_F(LinksPanelTest, DeletingTheChosenPictureCannotReplaceTheNextRow)
{
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    LinksPanel panel([&](auto, auto const &) {
        doc->getObjectById("b")->deleteObject();
        DocumentUndo::done(doc.get(), RC_("Undo", "Delete picture"), "");
        pump();
        return replacement;
    });
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto *list = child<Gtk::ListBox>(panel);
    ASSERT_TRUE(list && list->get_row_at_index(1));
    list->select_row(*list->get_row_at_index(1));
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(relink && relink->get_sensitive());
    g_signal_emit_by_name(relink->gobj(), "clicked");
    pump();
    EXPECT_FALSE(doc->getObjectById("b"));
    EXPECT_FALSE(list->get_row_at_index(5));
    EXPECT_EQ(cast<SPImage>(doc->getObjectById("a"))->linkedFile(), cast<SPImage>(doc->getObjectById("c"))->linkedFile());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    pump();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_TRUE(list->get_row_at_index(5));
}

TEST_F(LinksPanelTest, SelectNewPlacementBeforeTheListUpdates)
{
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    LinksPanel panel([&](auto, auto const &) { return replacement; });
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();

    auto *original = cast<SPImage>(doc->getObjectById("a"));
    auto const before = original->linkedFile();
    auto *repr = original->getRepr()->duplicate(doc->getReprDoc());
    repr->setAttribute("id", "new");
    doc->getReprRoot()->appendChild(repr);
    GC::release(repr);
    auto *placed = cast<SPImage>(doc->getObjectById("new"));
    ASSERT_TRUE(placed);
    desktop.getSelection()->set(placed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Duplicate picture"), "");
    pump();
    auto *list = child<Gtk::ListBox>(panel);
    ASSERT_TRUE(list && list->get_row_at_index(6));
    EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(6));
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(relink && relink->get_sensitive());
    g_signal_emit_by_name(relink->gobj(), "clicked");
    pump();
    EXPECT_EQ(original->linkedFile(), before);
    EXPECT_NE(placed->linkedFile(), before);

    // A canvas selection outside the filter mustn't silently target another row.
    auto *missing = child<Gtk::CheckButton>(panel);
    ASSERT_TRUE(missing);
    missing->set_active(true);
    ASSERT_TRUE(relink->get_sensitive());
    desktop.getSelection()->set(original);
    pump();
    EXPECT_FALSE(list->get_selected_row());
    EXPECT_FALSE(relink->get_sensitive());

    auto *next = original->getRepr()->duplicate(doc->getReprDoc());
    next->setAttribute("id", "filtered");
    doc->getReprRoot()->appendChild(next);
    GC::release(next);
    desktop.getSelection()->set(doc->getObjectById("filtered"));
    DocumentUndo::done(doc.get(), RC_("Undo", "Duplicate picture"), "");
    pump();
    EXPECT_FALSE(list->get_selected_row());
    EXPECT_FALSE(relink->get_sensitive());
}

TEST_F(LinksPanelTest, OriginalLocationReloadsAndFailedDecodePreservesLinkAndUndo)
{
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    std::string answer = source + ".lost";
    LinksPanel panel([&](auto, auto const &) { return answer; });
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();
    auto *list = child<Gtk::ListBox>(panel);
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(list && list->get_row_at_index(1) && relink);
    list->select_row(*list->get_row_at_index(1));
    auto *picture = cast<SPImage>(doc->getObjectById("b"));
    ASSERT_TRUE(picture && picture->linkMissing());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    gchar *bytes = nullptr;
    gsize size = 0;
    ASSERT_TRUE(g_file_get_contents(source.c_str(), &bytes, &size, nullptr));
    auto const wrong = folder + "/wrong.svg";
    auto const recovered = answer;
    auto cleanup = scope_exit([&] {
        g_free(bytes);
        g_remove(recovered.c_str());
        g_remove(wrong.c_str());
    });
    ASSERT_TRUE(g_file_set_contents(recovered.c_str(), bytes, size, nullptr));
    auto click = [&] { g_signal_emit_by_name(relink->gobj(), "clicked"); pump(); };
    click();
    EXPECT_FALSE(picture->linkMissing());
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());

    // The header describes a PNG. Loading it as an SVG will fail in the editor.
    ASSERT_TRUE(g_file_set_contents(wrong.c_str(), bytes, size, nullptr));
    answer = wrong;
    list->select_row(*list->get_row_at_index(0));
    auto *healthy = cast<SPImage>(doc->getObjectById("a"));
    ASSERT_TRUE(healthy && !healthy->linkMissing());
    click();
    EXPECT_FALSE(healthy->linkMissing());
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    // A failed decode cannot consume an earlier Redo, either.
    answer = replacement;
    click();
    auto const changed = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_NE(changed, before);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    pump();
    answer = wrong;
    click();
    ASSERT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    pump();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), changed);
}

TEST_F(LinksPanelTest, DifferentProportionsKeepThePlacementThroughUndoRedoAndRefresh)
{
    auto *wide = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 2, 1);
    ASSERT_TRUE(wide);
    auto release = scope_exit([&] { g_object_unref(wide); });
    gdk_pixbuf_fill(wide, 0x3366ccff);
    ASSERT_TRUE(gdk_pixbuf_save(wide, replacement.c_str(), "png", nullptr, nullptr));
    auto *other = doc->getObjectById("c");
    ASSERT_TRUE(other);
    other->getRepr()->setAttribute("width", "40");
    doc->ensureUpToDate();
    DocumentUndo::done(doc.get(), RC_("Undo", "Size picture"), "");

    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto answer = replacement;
    LinksPanel panel([&](auto, auto const &) { return answer; });
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();
    auto *list = child<Gtk::ListBox>(panel);
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(list && relink);
    auto click = [&](int index) {
        list->select_row(*list->get_row_at_index(index));
        g_signal_emit_by_name(relink->gobj(), "clicked");
        pump();
    };
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    for (int index : {0, 2}) {
        auto *item = index ? other : doc->getObjectById("a"); // a has a clone
        auto *node = item->getRepr();
        auto const original = cast<SPImage>(item)->linkedFile();
        click(index);
        ASSERT_NE(cast<SPImage>(item)->linkedFile(), original);
        EXPECT_STREQ(node->attribute("width"), index ? "40" : "20");
        EXPECT_STREQ(node->attribute("height"), "20");
        auto const after = sp_repr_save_buf(doc->getReprDoc());
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        pump();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        pump();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), after);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        pump();
    }
    DocumentUndo::clearUndo(doc.get());
    doc->setModifiedSinceSave(false);
    ASSERT_TRUE(gdk_pixbuf_save(wide, source.c_str(), "png", nullptr, nullptr));
    answer = source;
    click(0);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(LinksPanelTest, GoToSecondPictureInClonedGroupKeepsItsRow)
{
    svg.insert(svg.find("<image id='a'"), "<g id='pair'>");
    svg.insert(svg.find("<image id='c'"), "</g>");
    svg.insert(svg.find("</svg>"), "<use id='pairCopy' href='#pair'/>");
    doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    LinksPanel panel;
    panel.setDesktop(&desktop);
    auto detach = scope_exit([&] { panel.setDesktop(nullptr); });
    pump();
    auto *list = child<Gtk::ListBox>(panel);
    auto *go = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_first_child());
    auto *relink = dynamic_cast<Gtk::Button *>(panel.get_last_child()->get_last_child());
    ASSERT_TRUE(list && go && relink && list->get_row_at_index(7));
    list->select_row(*list->get_row_at_index(7));
    ASSERT_TRUE(go->get_sensitive());
    g_signal_emit_by_name(go->gobj(), "clicked");
    pump();
    EXPECT_EQ(desktop.getSelection()->singleItem(), doc->getObjectById("pairCopy"));
    EXPECT_EQ(list->get_selected_row(), list->get_row_at_index(7));
    EXPECT_FALSE(relink->get_sensitive());
}

} // namespace
} // namespace Inkscape::UI::Dialog
