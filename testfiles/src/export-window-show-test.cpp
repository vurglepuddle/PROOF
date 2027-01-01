// SPDX-License-Identifier: GPL-2.0-or-later
#include "config.h"
#include <algorithm>
#include <cmath>
#include <gtest/gtest.h>
#include "colors/spaces/enum.h"
#include "display/retained-samples.h"
#include "document-undo.h"
#include "gradient-chemistry.h"
#include "ui/dialog/color-item.h"
#include "ui/dialog/document-properties.h"
#include "ui/dialog/object-attributes.h"
#include "ui/dialog/export-window/window.h"
#include "ui/dialog/fill-and-stroke.h"
#include "object/sp-gradient.h"
#include "object/sp-item.h"
#include "object/sp-namedview.h"
#include "object/sp-root.h"
#include "object/sp-text.h"
#include "preferences.h"
#include "type-settings.h"
#include "text-editing.h"
#include "ui/toolbar/text-toolbar.h"
#include "ui/toolbar/page-toolbar.h"
#include "page-manager.h"
#include "object/sp-page.h"
#include "desktop-test-application.h"
#include "ui/tools/text-tool.h"
#include "ui/themes.h"
#include "document.h"
#include "desktop.h"
#include "selection.h"
#include "io/resource.h"
#include "util/scope_exit.h"
#include "extension/init.h"
#include "extension/internal/ai/ai-native-import.h"
#include "extension/internal/ai/ai-native-reader.h"
#include "extension/internal/ai/ai-native-writer.h"
#include "extension/output.h"
#include "inkscape.h"
#include "ui/util.h"
#include "xml/attribute-record.h"
#include "xml/repr.h"
#include "ui/widget/generic/spin-button.h"
#include "ui/widget/gradient-editor.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/ink-inspector.h"
#include "ui/widget/ink-tint.h"
#include "ui/widget/paint-switch.h"
#include "ui/widget/swatch-editor.h"
#include "desktop-style.h"
#include "spot-ink.h"
#include "style.h"
#include <glibmm/convert.h>
#include <glibmm/fileutils.h>
#include <glibmm/main.h>
#include <glib/gstdio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gtkmm/init.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/togglebutton.h>
#include <pangomm/layout.h>

namespace Inkscape::UI::Dialog {

static void setup_pictures()
{
    static bool const ready = [] {
        init_desktop_test_application("ExportWindowPictures");
        UI::Widget::register_all();
        Extension::init();
        return true;
    }();
    (void)ready;
}

static void wait_for_paint();
static GdkTexture *paint_picture(GtkWidget *root);

} // namespace Inkscape::UI::Dialog

namespace Inkscape::UI::Dialog::ExportPlanning {

// Only this test opens a window. No input, desktop, format dialogs or file exports.
class WindowPictures {
public:
    static void previews()
    {
        auto restore = Preferences::get()->temporaryPreferences();
        Preferences::get()->remove("/dialogs/export-window/rows");
        std::string svg = R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
               width="100px" height="50px" viewBox="300 150 100 50">
            <sodipodi:namedview inkscape:export-bgcolor="#2468ac"/>
            <defs>)svg";
        for (int i = 0; i < 20; ++i) {
            svg += "<view id='page" + std::to_string(i) + "' viewBox='" + std::to_string(300 + i * 120) +
                   " 150 100 50'/>";
        }
        svg += R"svg(</defs>
            <g id="layer" inkscape:groupmode="layer">
              <g opacity="0.5"><rect id="red" x="310" y="165" width="50" height="20" fill="red"/></g>
              <rect id="blue" x="340" y="155" width="20" height="40" fill="blue"/>
            </g>
            <rect id="other" x="460" y="165" width="20" height="20" fill="green"/>
          </svg>)svg";
        auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto red = cast<SPItem>(doc->getObjectById("red"));
        auto blue = cast<SPItem>(doc->getObjectById("blue"));
        ASSERT_TRUE(red && blue);
        desktop.getSelection()->set(red);
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->set_default_size(1180, 880);
        win->present();
        auto const original = sp_repr_save_buf(doc->getReprDoc());

        // Keep old surfaces alive. Every actual render creates a new one.
        auto surfaces = [&] {
            wait_for_paint();
            std::vector<Surface> images;
            for (auto const &tile : win->_tiles.tiles()) {
                auto image = win->_grid.thumbnails.get(tile, [](Tile const &) {
                    ADD_FAILURE() << "Thumbnail idle did not finish";
                    return Surface{};
                });
                EXPECT_TRUE(image);
                images.push_back(image);
            }
            return images;
        };
        auto pixel = [](Surface const &image, int x, int y) -> uint32_t {
            if (!image) return 0;
            auto row = image->get_data() + (image->get_height() * y / 100) * image->get_stride();
            return reinterpret_cast<uint32_t const *>(row)[image->get_width() * x / 100];
        };
        auto pages = surfaces();
        ASSERT_EQ(pages.size(), 20u);
        ASSERT_TRUE(pages[0]);
        EXPECT_EQ(pages[0]->get_width(), 2 * pages[0]->get_height());
        EXPECT_EQ(pixel(pages[0], 50, 50), 0xff0000ffu);
        EXPECT_EQ(pixel(pages[0], 80, 50), 0u);
        EXPECT_EQ(pixel(pages[1], 50, 50), 0xff008000u);

        // Sample the real composited card, including its letterbox margin.
        auto root = GTK_WIDGET(win->gobj());
        auto picture = UI::for_each_descendant(win->_grid, [](Gtk::Widget &w) {
            return w.has_css_class("export-picture") && w.get_mapped()
                 ? UI::ForEachResult::_break : UI::ForEachResult::_continue;
        });
        ASSERT_TRUE(picture);
        graphene_rect_t bounds;
        ASSERT_TRUE(gtk_widget_compute_bounds(GTK_WIDGET(picture->gobj()), root, &bounds));
        auto sample = [&] {
            auto texture = paint_picture(root);
            if (!texture) {
                ADD_FAILURE() << "Could not snapshot the tile";
                return std::pair<uint32_t, uint32_t>{};
            }
            auto width = gdk_texture_get_width(texture);
            std::vector<uint32_t> pixels(width * gdk_texture_get_height(texture));
            gdk_texture_download(texture, reinterpret_cast<guchar *>(pixels.data()), 4 * width);
            g_object_unref(texture);
            auto x = int(bounds.origin.x + .8 * bounds.size.width);
            return std::pair{pixels.at(width * int(bounds.origin.y + .5 * bounds.size.height) + x),
                             pixels.at(width * int(bounds.origin.y + 6) + x)};
        };
        auto initial = sample();
        EXPECT_EQ(initial.first, 0xff2468acu);
        win->_colour.set_active(2);
        EXPECT_EQ(surfaces(), pages);
        auto black = sample();
        EXPECT_EQ(black.first, 0xff000000u);
        EXPECT_EQ(black.second, initial.second);
        win->_picker.setColor(Colors::Color(0x00ff0080));
        win->_colour.set_active(3);
        EXPECT_EQ(surfaces(), pages);
        auto tint = sample().first;
        EXPECT_GT((tint >> 8) & 255, (tint & 255) + 120);

        auto adjustment = win->_grid.get_vadjustment();
        adjustment->set_value(180);
        wait_for_paint();
        auto scroll = adjustment->get_value();
        ASSERT_GT(scroll, 0);
        win->_grid.tick(4, false);
        win->_folder.set_text("preview-folder");
        auto suffix = dynamic_cast<Gtk::Entry *>(UI::for_each_descendant(win->_formats, [](Gtk::Widget &w) {
            auto entry = dynamic_cast<Gtk::Entry *>(&w);
            return entry && entry->get_placeholder_text() == _("Suffix") ? UI::ForEachResult::_break
                                                                         : UI::ForEachResult::_continue;
        }));
        ASSERT_TRUE(suffix);
        suffix->set_text("-preview");
        EXPECT_EQ(surfaces(), pages);
        win->_selected_only.set_active(true);
        auto selected = surfaces();
        ASSERT_EQ(selected.size(), pages.size());
        EXPECT_NE(selected[0], pages[0]);
        EXPECT_EQ(pixel(selected[0], 50, 50), 0x80800000u);
        EXPECT_EQ(pixel(selected[1], 50, 50), 0u);
        desktop.getSelection()->set(blue);
        auto changed = surfaces();
        ASSERT_EQ(changed.size(), pages.size());
        EXPECT_NE(changed[0], selected[0]);
        EXPECT_EQ(pixel(changed[0], 50, 50), 0xff0000ffu);
        EXPECT_EQ(pixel(changed[0], 20, 50), 0u);
        for (unsigned i = 1; i < selected.size(); ++i) EXPECT_EQ(changed[i], selected[i]);
        EXPECT_FALSE(win->_tiles.tiles()[4].checked);
        EXPECT_DOUBLE_EQ(adjustment->get_value(), scroll);
        EXPECT_EQ(win->_folder.get_text(), "preview-folder");
        EXPECT_EQ(suffix->get_text(), "-preview");
        EXPECT_EQ(win->background(), 0x00ff0080u);
        desktop.getSelection()->clear();
        auto blank = surfaces();
        ASSERT_EQ(blank.size(), pages.size());
        EXPECT_EQ(pixel(blank[0], 50, 50), 0u);
        EXPECT_EQ(win->_plan.state, State::NoSelection);
        desktop.getSelection()->set(red);
        win->mode(Mode::Layers);
        auto layer = surfaces();
        ASSERT_EQ(layer.size(), 1u);
        EXPECT_EQ(pixel(layer[0], 80, 50), 0x80800000u);
        win->_selected_only.set_active(false);
        EXPECT_EQ(pixel(surfaces().at(0), 80, 50), 0xff0000ffu);
        win->mode(Mode::Selection);
        EXPECT_EQ(pixel(surfaces().at(0), 80, 50), 0xff0000ffu);
        win->_only.set_active(true);
        auto isolated = surfaces();
        ASSERT_EQ(isolated.size(), 1u);
        EXPECT_EQ(pixel(isolated[0], 80, 50), 0x80800000u);
        win->_each.set_active(true);
        win->_grid.tick(0, false);
        EXPECT_EQ(surfaces(), isolated);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    }

    static void background_write()
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto uuid = g_uuid_string_random();
        auto folder = Glib::build_filename(profile, std::string("export-check-") + uuid);
        g_free(uuid);
        ASSERT_EQ(g_mkdir(folder.c_str(), 0700), 0);
        auto filename = Glib::build_filename(folder, "background.png");
        auto cleanup = scope_exit([&] {
            if (g_file_test(filename.c_str(), G_FILE_TEST_IS_DIR)) g_rmdir(filename.c_str());
            else g_unlink(filename.c_str());
            g_rmdir(folder.c_str());
        });
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        prefs->remove("/dialogs/export-window/rows");
        prefs->remove("/dialogs/export/defaultxdpi/value");
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="48px" height="32px">
            <rect x="8" y="8" width="20" height="12" fill="red"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->mode(Mode::Pages);
        win->_folder.set_text(Glib::filename_to_utf8(folder));
        win->_name.set_text("background");
        win->_after.set_active(false);
        win->present();
        wait_for_paint();
        DocumentUndo::setUndoSensitive(doc.get(), true);
        auto const original = sp_repr_save_buf(doc->getReprDoc());
        win->_colour.set_active(2);
        ASSERT_EQ(win->background(), 0x000000ffu);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        for (auto outcome : {Outcome::Cancelled, Outcome::Failed, Outcome::Written}) {
            SCOPED_TRACE(static_cast<int>(outcome));
            ASSERT_EQ(win->_plan.outputs.size(), 1u);
            ASSERT_EQ(Glib::filename_from_utf8(win->_plan.outputs[0].file.filename), filename);
            ASSERT_FALSE(g_file_test(filename.c_str(), G_FILE_TEST_EXISTS));
            win->start(false);
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            if (outcome == Outcome::Cancelled) win->_run->cancel();
            // Simulate the destination becoming unavailable after planning.
            if (outcome == Outcome::Failed) ASSERT_EQ(g_mkdir(filename.c_str(), 0700), 0);
            EXPECT_FALSE(win->advance());
            ASSERT_EQ(win->_run->results[0].outcome, outcome) << win->_run->results[0].reason;
            if (outcome == Outcome::Failed) {
                ASSERT_EQ(g_rmdir(filename.c_str()), 0);
                ASSERT_TRUE(win->_retry.get_visible());
                ASSERT_TRUE(win->_snapshot);
                ASSERT_EQ(win->_back, 0x000000ffu);
                win->_picker.setColor(Colors::Color(0x2468acff));
                win->_colour.set_active(3);
                ASSERT_EQ(win->background(), 0x2468acffu);
                EXPECT_FALSE(win->_retry.get_visible());
                EXPECT_FALSE(win->_snapshot);
                EXPECT_TRUE(win->_after.get_visible());
            }
            if (outcome != Outcome::Written) EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
        }
        auto img = gdk_pixbuf_new_from_file(filename.c_str(), nullptr);
        ASSERT_TRUE(img);
        auto rgba = gdk_pixbuf_get_pixels(img);
        EXPECT_EQ(rgba[0], 0x24);
        EXPECT_EQ(rgba[1], 0x68);
        EXPECT_EQ(rgba[2], 0xac);
        g_object_unref(img);
        auto stored = Colors::Color::parse(doc->getNamedView()->getAttribute("inkscape:export-bgcolor"));
        ASSERT_TRUE(stored);
        EXPECT_EQ(stored->toRGBA(), 0x2468acffu);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    }

    // Retry writes the copy of the drawing made for the first try. It has to go once an edit makes that copy
    // out of date, however late the edit is reported. Selecting an object is no edit.
    static void retry_after_edit()
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto uuid = g_uuid_string_random();
        auto folder = Glib::build_filename(profile, std::string("retry-check-") + uuid);
        g_free(uuid);
        ASSERT_EQ(g_mkdir(folder.c_str(), 0700), 0);
        auto filename = Glib::build_filename(folder, "retry.png");
        auto cleanup = scope_exit([&] {
            if (g_file_test(filename.c_str(), G_FILE_TEST_IS_DIR)) g_rmdir(filename.c_str());
            else g_unlink(filename.c_str());
            g_rmdir(folder.c_str());
        });
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        prefs->remove("/dialogs/export-window/rows");
        prefs->remove("/dialogs/export/defaultxdpi/value");
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="48px" height="32px">
            <rect id="art" width="48" height="32" fill="#ff0000"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto art = cast<SPItem>(doc->getObjectById("art"));
        ASSERT_TRUE(art);
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->mode(Mode::Pages);
        win->_folder.set_text(Glib::filename_to_utf8(folder));
        win->_name.set_text("retry");
        win->_after.set_active(false);
        win->present();
        auto exists = [&] { return bool(g_file_test(filename.c_str(), G_FILE_TEST_EXISTS)); };
        auto edit = [&] { art->getRepr()->setAttribute("fill", "#0000ff"); };
        auto retry = [&] { g_signal_emit_by_name(win->_retry.gobj(), "clicked"); };
        auto painted = [&]() -> std::string {
            auto image = gdk_pixbuf_new_from_file(filename.c_str(), nullptr);
            if (!image) return "nothing";
            auto rgb = gdk_pixbuf_get_pixels(image) +
                       (gdk_pixbuf_get_height(image) / 2) * gdk_pixbuf_get_rowstride(image) +
                       (gdk_pixbuf_get_width(image) / 2) * gdk_pixbuf_get_n_channels(image);
            std::string colour = rgb[0] > rgb[2] ? "red" : rgb[2] > rgb[0] ? "blue" : "another colour";
            g_object_unref(image);
            return colour;
        };
        // Reported and Pending edits come during the export, the latter without the document's signal yet.
        enum class Change { None, Selection, Reported, Pending, BeforeRetry };
        for (auto change : {Change::None, Change::Selection, Change::Reported, Change::Pending, Change::BeforeRetry}) {
            SCOPED_TRACE(static_cast<int>(change));
            bool const edited = change != Change::None && change != Change::Selection;
            art->getRepr()->setAttribute("fill", "#ff0000");
            doc->ensureUpToDate();
            wait_for_paint();
            // An existing file would open the prompt.
            ASSERT_FALSE(exists());
            win->start(false);
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            ASSERT_EQ(win->_run->plan.outputs.size(), 1u);
            ASSERT_EQ(Glib::filename_from_utf8(win->_run->plan.outputs[0].file.filename), filename);
            // The destination is unavailable, as when another program keeps the file open.
            ASSERT_EQ(g_mkdir(filename.c_str(), 0700), 0);
            if (change == Change::Selection) desktop.getSelection()->set(art);
            if (change == Change::Reported || change == Change::Pending) edit();
            if (change == Change::Reported) doc->ensureUpToDate();
            EXPECT_FALSE(win->advance());
            ASSERT_EQ(win->_run->results[0].outcome, Outcome::Failed);
            ASSERT_EQ(g_rmdir(filename.c_str()), 0);
            if (change == Change::BeforeRetry) {
                ASSERT_TRUE(win->_retry.get_visible());
                // No event is handled in between, as when both wait for a busy window.
                edit();
                retry();
                EXPECT_FALSE(win->_busy);
                EXPECT_FALSE(win->_message.empty());
            }
            EXPECT_EQ(win->_retry.get_visible(), !edited);
            EXPECT_EQ(bool(win->_snapshot), !edited);
            EXPECT_FALSE(exists());

            // Export writes what is in the drawing now. Without an edit, Retry still does its work.
            if (edited) win->start(false);
            else retry();
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            EXPECT_FALSE(win->advance());
            ASSERT_EQ(win->_run->results[0].outcome, Outcome::Written) << win->_run->results[0].reason;
            EXPECT_EQ(painted(), edited ? "blue" : "red");
            EXPECT_FALSE(win->_retry.get_visible());
            ASSERT_EQ(g_unlink(filename.c_str()), 0);
            desktop.getSelection()->clear();
        }
    }

    // The 1x file is written and the 2x file only on Retry. The drawing has to remember the same as if
    // both had been written at once, or the next export would aim the 2x size at the 1x file.
    static void retry_keeps_drawing_hint()
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto uuid = g_uuid_string_random();
        auto folder = Glib::build_filename(profile, std::string("retry-hint-") + uuid);
        g_free(uuid);
        ASSERT_EQ(g_mkdir(folder.c_str(), 0700), 0);
        auto once = Glib::build_filename(folder, "panel.png");
        auto twice = Glib::build_filename(folder, "panel@2x.png");
        auto cleanup = scope_exit([&] {
            g_unlink(once.c_str());
            if (g_file_test(twice.c_str(), G_FILE_TEST_IS_DIR)) g_rmdir(twice.c_str());
            else g_unlink(twice.c_str());
            g_rmdir(folder.c_str());
        });
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        constexpr auto key = "/dialogs/export-window/rows";
        Recipe png{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
        auto large = png;
        large.row.size.value = 2;
        large.row.format.suffix = "@2x";
        prefs->setString(key, encode_rows({png, large}));
        prefs->setBool("/dialogs/export-window/open", false);
        prefs->remove("/dialogs/export/defaultxdpi/value");
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="48px" height="32px">
            <rect width="48" height="32" fill="red"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->setDocumentFilename(Glib::build_filename(profile, "drawing.svg").c_str());
        doc->ensureUpToDate();
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        {
            auto win = std::make_shared<ExportWindow>(*doc, &desktop);
            auto close = scope_exit([&] { win->close_document(); });
            win->_name.set_text("panel");
            win->_folder.set_text(Glib::filename_to_utf8(folder));
            win->present();
            wait_for_paint();
            ASSERT_EQ(win->_plan.outputs.size(), 2u);
            ASSERT_EQ(Glib::filename_from_utf8(win->_plan.outputs[0].file.filename), once);
            ASSERT_EQ(Glib::filename_from_utf8(win->_plan.outputs[1].file.filename), twice);
            win->start(false);
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            // The second destination is unavailable, as when another program keeps the file open.
            ASSERT_EQ(g_mkdir(twice.c_str(), 0700), 0);
            ASSERT_TRUE(win->advance());
            EXPECT_FALSE(win->advance());
            ASSERT_EQ(win->_run->results[0].outcome, Outcome::Written) << win->_run->results[0].reason;
            ASSERT_EQ(win->_run->results[1].outcome, Outcome::Failed);
            ASSERT_EQ(g_rmdir(twice.c_str()), 0);
            ASSERT_TRUE(win->_retry.get_visible());
            g_signal_emit_by_name(win->_retry.gobj(), "clicked");
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            EXPECT_FALSE(win->advance());
            ASSERT_EQ(win->_run->results[1].outcome, Outcome::Written) << win->_run->results[1].reason;
        }
        auto root = doc->getRoot();
        EXPECT_EQ(Glib::path_get_basename(root->getExportFilename().raw()), "panel.png");
        EXPECT_DOUBLE_EQ(root->getExportDpi().x(), 96);

        // Without the saved rows, as on another computer, the size comes from the drawing.
        prefs->remove(key);
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        ASSERT_EQ(win->_plan.outputs.size(), 1u);
        auto const &out = win->_plan.outputs[0];
        EXPECT_EQ(Glib::filename_from_utf8(out.file.filename), once);
        ASSERT_TRUE(out.pixels);
        EXPECT_EQ(out.pixels->width, 48);
    }

    static void stable_tile_geometry()
    {
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        prefs->remove("/dialogs/export-window/rows");
        prefs->remove("/dialogs/export/defaultxdpi/value");
        std::string svg = R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               width="96px" height="48px"><defs>)svg";
        for (int i = 0; i < 12; ++i) {
            auto label = i == 0 ? "A very long artboard name with a distinguishing last word" : "Board";
            svg += "<view id='p" + std::to_string(i) + "' inkscape:label='" + label + std::to_string(i) +
                   "' viewBox='" + std::to_string(i * 100) + " 0 96 48'/>";
        }
        svg += "</defs><rect id='red' width='48' height='48' fill='red'/></svg>";
        auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto red = cast<SPItem>(doc->getObjectById("red"));
        ASSERT_TRUE(red);
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->set_default_size(1180, 880);
        win->present();
        // Compare actual allocations relative to the window. A row inserted
        // above the scroller would be invisible to a grid-relative check.
        using Rect = std::array<float, 4>;
        auto measure = [&] {
            wait_for_paint();
            std::map<std::string, Rect> boxes;
            UI::for_each_descendant(win->_grid, [&](Gtk::Widget &card) {
                if (!card.has_css_class("export-card") || !card.get_mapped()) return UI::ForEachResult::_continue;
                auto title = card.get_tooltip_text().raw();
                if (!title.starts_with("1. ") && !title.starts_with("2. ")) return UI::ForEachResult::_skip;
                UI::for_each_descendant(card, [&](Gtk::Widget &part) {
                    auto what = &part == &card ? "card" : part.has_css_class("export-picture") ? "picture" :
                                GTK_IS_CHECK_BUTTON(part.gobj()) ? "checkbox" : nullptr;
                    if (!what) return UI::ForEachResult::_continue;
                    graphene_rect_t bounds{};
                    EXPECT_TRUE(gtk_widget_compute_bounds(part.gobj(), GTK_WIDGET(win->gobj()), &bounds));
                    EXPECT_GT(bounds.size.width, 0);
                    EXPECT_GT(bounds.size.height, 0);
                    boxes[title.substr(0, 1) + what] = {bounds.origin.x, bounds.origin.y,
                                                        bounds.size.width, bounds.size.height};
                    return UI::ForEachResult::_continue;
                });
                return UI::ForEachResult::_skip;
            });
            return boxes;
        };
        auto baseline = measure();
        ASSERT_EQ(baseline.size(), 6u);
        ASSERT_EQ(win->_plan.outputs.size(), 12u);
        EXPECT_TRUE(win->_selected_only.get_mapped());
        EXPECT_FALSE(win->_selected_only.get_sensitive());
        EXPECT_FALSE(win->_selected_only.get_tooltip_text().empty());
        auto unchanged = [&](char const *step) {
            SCOPED_TRACE(step);
            auto current = measure();
            for (auto const &[key, bounds] : baseline) EXPECT_EQ(current[key], bounds) << key;
        };
        win->_grid.tick(0, false);
        unchanged("untick long name");
        win->_grid.tick(3, true);
        unchanged("range");
        g_signal_emit_by_name(win->_none.gobj(), "clicked");
        unchanged("none");
        g_signal_emit_by_name(win->_all.gobj(), "clicked");
        unchanged("all");
        auto size = dynamic_cast<Gtk::ComboBoxText *>(UI::for_each_descendant(win->_formats, [](Gtk::Widget &w) {
            auto combo = dynamic_cast<Gtk::ComboBoxText *>(&w);
            return combo && combo->get_active_text() == "1x" ? UI::ForEachResult::_break
                                                             : UI::ForEachResult::_continue;
        }));
        ASSERT_TRUE(size);
        size->set_active(3); // 2x
        unchanged("2x");
        ASSERT_EQ(win->_plan.outputs.size(), 12u);
        ASSERT_TRUE(win->_plan.outputs.front().pixels);
        EXPECT_EQ(win->_plan.outputs.front().pixels->width, 192);
        desktop.getSelection()->set(red);
        unchanged("select on canvas");
        EXPECT_TRUE(win->_selected_only.get_mapped());
        EXPECT_TRUE(win->_selected_only.get_sensitive());
        EXPECT_TRUE(win->_selected_only.get_tooltip_text().empty());
        win->_selected_only.set_active(true);
        unchanged("show only selected");
        desktop.getSelection()->clear();
        unchanged("clear with filter on");
        EXPECT_EQ(win->_plan.state, State::NoSelection);
        EXPECT_TRUE(win->_selected_only.get_active());
        EXPECT_TRUE(win->_selected_only.get_sensitive());
        win->_selected_only.set_active(false);
        unchanged("clear filter");
        EXPECT_EQ(win->_plan.outputs.size(), 12u);
        EXPECT_FALSE(win->_selected_only.get_sensitive());
        EXPECT_FALSE(win->_selected_only.get_tooltip_text().empty());
        win->mode(Mode::Document);
        EXPECT_EQ(win->_plan.outputs.size(), 1u);
        EXPECT_TRUE(win->_selected_only.get_visible());
        EXPECT_FALSE(win->_selected_only.get_sensitive());
        win->mode(Mode::Selection);
        EXPECT_FALSE(win->_selected_only.get_visible());
        EXPECT_TRUE(win->_each.get_visible());
        EXPECT_TRUE(win->_only.get_visible());

        auto detached = std::make_shared<ExportWindow>(*doc, nullptr);
        EXPECT_FALSE(detached->_options.get_visible());
        EXPECT_FALSE(detached->_selected_only.get_visible());
        EXPECT_EQ(detached->_plan.outputs.size(), 12u);
    }

    static void ticked_page_resolution()
    {
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        constexpr auto key = "/dialogs/export-window/rows";
        prefs->remove(key);
        prefs->setDouble("/dialogs/export/defaultxdpi/value", 150);
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               width="96px" height="48px" inkscape:export-xdpi="144" inkscape:export-batch-name="panel">
            <defs>
              <view id="a" viewBox="0 0 96 48"/>
              <view id="b" viewBox="100 0 96 48" inkscape:export-xdpi="300" inkscape:export-filename="other.png"/>
              <view id="c" viewBox="200 0 96 48" inkscape:export-xdpi="192"/>
            </defs>
            <rect width="296" height="48" fill="red"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto original = sp_repr_save_buf(doc->getReprDoc());
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->present();
        wait_for_paint();
        ASSERT_EQ(win->_tiles.tiles().size(), 3u);
        auto surfaces = [&] {
            std::vector<Surface> result;
            for (auto const &tile : win->_tiles.tiles()) {
                result.push_back(win->_grid.thumbnails.get(tile, [](Tile const &) {
                    ADD_FAILURE() << "Missing tile preview";
                    return Surface{};
                }));
            }
            return result;
        };
        auto pictures = surfaces();
        auto folder = win->directory();
        auto expect = [&](unsigned count, int dpi) {
            EXPECT_EQ(win->_name.get_text(), "panel");
            EXPECT_EQ(win->directory(), folder);
            ASSERT_EQ(win->_plan.outputs.size(), count);
            for (auto const &out : win->_plan.outputs) {
                ASSERT_TRUE(out.pixels);
                EXPECT_DOUBLE_EQ(out.pixels->dpi, dpi);
                EXPECT_EQ(out.pixels->width, dpi); // Every page is one inch wide.
                if (count == 1) EXPECT_EQ(Glib::path_get_basename(out.file.filename), "panel.png");
            }
        };
        auto all = [&] { g_signal_emit_by_name(win->_all.gobj(), "clicked"); };
        auto none = [&] { g_signal_emit_by_name(win->_none.gobj(), "clicked"); };
        expect(3, 144);
        win->_grid.tick(0, false);
        expect(2, 144);
        win->_grid.tick(2, false);
        expect(1, 300);
        win->refresh_art(); // Recheck also runs immediately before writing.
        expect(1, 300);
        none();
        EXPECT_EQ(win->_plan.state, State::NothingTicked);
        win->_grid.tick(2, false);
        expect(1, 192);
        all();
        expect(3, 144);
        win->_grid.tick(1, false);
        win->_grid.tick(2, true); // Leave just the unhinted first page.
        expect(1, 144);
        wait_for_paint();
        EXPECT_EQ(surfaces(), pictures);
        EXPECT_FALSE(win->_rows_edited);
        EXPECT_FALSE(prefs->hasPref(key));

        auto size = dynamic_cast<Gtk::ComboBoxText *>(UI::for_each_descendant(win->_formats, [](Gtk::Widget &w) {
            auto combo = dynamic_cast<Gtk::ComboBoxText *>(&w);
            return combo && combo->get_active_text() == "1.5x" ? UI::ForEachResult::_break
                                                               : UI::ForEachResult::_continue;
        }));
        ASSERT_TRUE(size);
        size->set_active(4); // 3x
        none();
        win->_grid.tick(1, false);
        expect(1, 288);
        win->close_document();
        ASSERT_TRUE(prefs->hasPref(key));
        win = std::make_shared<ExportWindow>(*doc, &desktop);
        win->present();
        wait_for_paint();
        none();
        win->_grid.tick(2, false);
        win->refresh_art();
        expect(1, 288);
        g_signal_emit_by_name(win->_formats.defaults.gobj(), "clicked");
        expect(1, 192);
        all();
        expect(3, 144);
        g_signal_emit_by_name(win->_formats.defaults.gobj(), "clicked");
        expect(3, 288);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    }

    static void target_filenames()
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        prefs->remove("/dialogs/export-window/rows");
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               width="96" height="48" inkscape:export-batch-name="catalog" inkscape:export-batch-path="old">
            <rect id="a" width="16" height="16" inkscape:export-filename="portraits/avatar.png"/>
            <rect id="b" x="32" width="16" height="16"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->setDocumentFilename(Glib::build_filename(profile, "catalog.svg").c_str());
        doc->ensureUpToDate();
        auto a = cast<SPItem>(doc->getObjectById("a"));
        auto b = cast<SPItem>(doc->getObjectById("b"));
        ASSERT_TRUE(a && b);
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        auto original = sp_repr_save_buf(doc->getReprDoc());
        // An explicit folder remembered for this drawing supersedes the
        // older batch path. A named object still has its own destination.
        {
            auto seed = std::make_shared<ExportWindow>(*doc, &desktop);
            seed->_folder.set_text("saved");
            seed->remember();
        }
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        auto expect = [&](char const *folder, char const *name) {
            auto directory = Glib::filename_to_utf8(Glib::build_filename(profile, folder)).raw();
            EXPECT_EQ(win->directory(), directory);
            EXPECT_EQ(win->_name.get_text(), name);
            ASSERT_EQ(win->_plan.outputs.size(), 1u);
            EXPECT_EQ(win->_plan.outputs.front().file.filename,
                      Glib::build_filename(directory, std::string(name) + ".png"));
        };
        expect("saved", "catalog");
        desktop.getSelection()->set(a);
        win->mode(Mode::Selection);
        expect("portraits", "avatar");
        desktop.getSelection()->set(b);
        win->refresh_art();
        expect("saved", "catalog");
        desktop.getSelection()->set(a);
        win->refresh_art();
        expect("portraits", "avatar");
        desktop.getSelection()->add(b);
        win->refresh_art();
        expect("saved", "catalog");
        desktop.getSelection()->set(a);
        win->refresh_art();
        win->mode(Mode::Document);
        expect("saved", "catalog");
        win->mode(Mode::Selection);
        win->_name.set_text("manual");
        desktop.getSelection()->set(b);
        win->refresh_art();
        expect("saved", "manual");
        desktop.getSelection()->set(a);
        win->refresh_art();
        expect("portraits", "manual");
        win->remember();
        win = std::make_shared<ExportWindow>(*doc, &desktop);
        expect("saved", "catalog");
        win->mode(Mode::Selection);
        win->_folder.set_text("chosen");
        desktop.getSelection()->set(b);
        win->refresh_art();
        expect("chosen", "catalog");
        desktop.getSelection()->set(a);
        win->refresh_art();
        expect("chosen", "avatar");
        win->_name.set_text("manual");
        desktop.getSelection()->set(b);
        win->refresh_art();
        expect("chosen", "manual");
        desktop.getSelection()->set(a);
        win->refresh_art();
        expect("chosen", "manual");
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    }

    enum class CustomSubmit { Shortcut, Converted, Click, Expression };

    static void custom_area_shortcut(CustomSubmit how = CustomSubmit::Shortcut)
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="96" height="48"><rect width="96" height="48"/></svg>)svg"));
        ASSERT_TRUE(doc);
        auto uuid = g_uuid_string_random();
        auto path = Glib::build_filename(profile, std::string(uuid) + ".svg");
        g_free(uuid);
        doc->setDocumentFilename(path.c_str());
        auto win = std::make_shared<ExportWindow>(*doc, nullptr);
        auto close = scope_exit([&] { win->close_document(); });
        win->mode(Mode::Custom);
        win->present();
        wait_for_paint();
        ASSERT_EQ(win->_plan.state, State::Ready);
        ASSERT_EQ(win->_plan.replacements, 0u);
        auto &width = win->_coords[2];
        ASSERT_DOUBLE_EQ(width.get_value(), 96);
        ASSERT_TRUE(width.grab_focus());
        // Deliver Ctrl+Enter before the spin receives Enter or loses focus.
        auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(win->gobj()));
        auto cleanup = scope_exit([&] { g_object_unref(controllers); });
        auto submit = [&](char const *text = nullptr) {
            if (text) width.set_text(text);
            gboolean handled = FALSE;
            for (guint i = 0; i < g_list_model_get_n_items(controllers) && !handled; ++i) {
                auto controller = g_list_model_get_item(controllers, i);
                auto unref = scope_exit([&] { g_object_unref(controller); });
                if (GTK_IS_EVENT_CONTROLLER_KEY(controller) &&
                    gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(controller)) == GTK_PHASE_CAPTURE) {
                    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_Return, 0u, GDK_CONTROL_MASK, &handled);
                }
            }
            // Do not iterate the main loop or run a writer.
            win->_advance.disconnect();
            return handled;
        };
        if (how == CustomSubmit::Shortcut) {
            for (auto invalid : {"", "64bad", "0", "nan"}) {
                SCOPED_TRACE(invalid);
                ASSERT_TRUE(submit(invalid));
                ASSERT_FALSE(win->_run);
                EXPECT_DOUBLE_EQ(width.get_value(), 96);
                EXPECT_EQ(width.get_text(), invalid);
            }
            ASSERT_TRUE(submit("64"));
        } else {
            win->_formats.hint(600, 96);
            if (how == CustomSubmit::Converted) {
                // The width would clamp to .01 in. X and Y already fit but must not change either.
                std::array const before{12., -24., .1, 48.};
                for (unsigned i = 0; i < before.size(); ++i) win->_coords[i].set_value(before[i]);
                win->_units.set_active_text("in");
                EXPECT_EQ(win->_units.get_active_text(), "px");
                EXPECT_EQ(win->_unit, "px");
                for (unsigned i = 0; i < before.size(); ++i) EXPECT_DOUBLE_EQ(win->_coords[i].get_value(), before[i]);
            }
            if (how == CustomSubmit::Expression) {
                EXPECT_FALSE(width.get_numeric());
                EXPECT_FALSE(width.get_tooltip_text().empty());
                auto text = gtk_editable_get_delegate(GTK_EDITABLE(width.gobj()));
                ASSERT_TRUE(text);
                for (auto invalid : {"20 mm +", "-1 mm", "1/0", "4 pt * 3 cm", "3 ptx", "4 rad", "10000000 + 1"}) {
                    SCOPED_TRACE(invalid);
                    width.set_text(invalid);
                    g_signal_emit_by_name(text, "activate");
                    EXPECT_EQ(width.get_text(), invalid);
                    EXPECT_TRUE(width.has_css_class("error"));
                    EXPECT_NE(win->_message, win->idle_status());
                    ASSERT_TRUE(win->_export.grab_focus());
                    EXPECT_EQ(width.get_text(), invalid);
                    EXPECT_NE(win->_message, win->idle_status());
                    ASSERT_TRUE(submit());
                    ASSERT_FALSE(win->_run);
                    EXPECT_TRUE(UI::contains_focus(width));
                    EXPECT_EQ(width.get_text(), invalid);
                    EXPECT_DOUBLE_EQ(width.get_value(), 96);
                }
                win->_units.set_active_text("in");
                EXPECT_EQ(win->_unit, "px");
                EXPECT_EQ(width.get_text(), "10000000 + 1");

                width.set_text("20 mm + 3 pt");
                g_signal_emit_by_name(text, "activate");
                EXPECT_FALSE(width.has_css_class("error"));
                EXPECT_NEAR(width.get_value(), 20 * 96. / 25.4 + 4, 1e-9);

                // This point measurement sits exactly on the minimum in inches.
                width.set_text("0.72 pt");
                width.update();
                win->_units.set_active_text("in");
                ASSERT_EQ(win->_unit, "in");
                EXPECT_NEAR(width.get_value(), .01, 1e-15);
                auto const minimum = width.get_text();
                ASSERT_TRUE(submit("0.72 pt - 0.0001 pt"));
                ASSERT_FALSE(win->_run);
                EXPECT_EQ(width.get_text(), "0.72 pt - 0.0001 pt");
                width.set_text("0.72 pt");
                width.update();
                EXPECT_EQ(width.get_text(), minimum);
                EXPECT_EQ(win->_message, win->idle_status());
                win->_units.set_active_text("px");
                ASSERT_EQ(win->_unit, "px");

                // Pending bare values still belong to px while the menu changes.
                win->_coords[3].set_value(36);
                width.set_text("100 / 2 + 50");
            } else {
                width.set_value(100);
            }
            win->_units.set_active_text("in");
            ASSERT_EQ(win->_units.get_active_text(), "in");
            ASSERT_EQ(win->_unit, "in");
            ASSERT_NEAR(width.get_value(), 100. / 96, 1e-10);
            auto shown = width.get_text();
            // Neither leaving a field nor submitting its rounded display is an edit.
            width.update();
            ASSERT_TRUE(win->_export.grab_focus());
            ASSERT_TRUE(width.grab_focus());
            ASSERT_NEAR(width.get_value(), 100. / 96, 1e-10);
            if (how == CustomSubmit::Expression) {
                auto &x = win->_coords[0];
                x.set_text("-10000000 - 1");
                ASSERT_TRUE(submit());
                ASSERT_FALSE(win->_run);
                EXPECT_TRUE(UI::contains_focus(x));
                EXPECT_EQ(x.get_text(), "-10000000 - 1");
                x.set_text("-1 in / 8");
                win->_coords[1].set_text("12 pt + 1 px");
                win->_coords[3].set_text("1/2 in");
                ASSERT_TRUE(submit());
            } else if (how == CustomSubmit::Converted) {
                ASSERT_TRUE(submit());
            } else {
                auto click = [&] {
                    g_signal_emit_by_name(win->_export.gobj(), "clicked");
                    win->_advance.disconnect();
                };
                for (auto invalid : {"", "bad", "0", "10000001"}) {
                    SCOPED_TRACE(invalid);
                    width.set_text(invalid);
                    width.update();
                    ASSERT_TRUE(win->_export.grab_focus());
                    click();
                    ASSERT_FALSE(win->_run);
                    EXPECT_TRUE(UI::contains_focus(width));
                    EXPECT_EQ(width.get_text(), invalid);
                    EXPECT_NEAR(width.get_value(), 100. / 96, 1e-10);
                }
                // A unit change must not replace the unfinished edit with the old width.
                win->_units.set_active_text("mm");
                EXPECT_EQ(win->_units.get_active_text(), "in");
                EXPECT_EQ(width.get_text(), "10000001");
                // Entering the same rounded text deliberately means exactly 1.04 in.
                width.set_text(shown);
                click();
            }
        }
        ASSERT_TRUE(win->_run);
        win->_run->cancel();
        ASSERT_EQ(win->_run->plan.outputs.size(), 1u);
        auto const &out = win->_run->plan.outputs.front();
        auto const shortcut = how == CustomSubmit::Shortcut;
        if (how == CustomSubmit::Expression) {
            EXPECT_NEAR(out.file.item.area.left(), -12, 1e-9);
            EXPECT_NEAR(out.file.item.area.top(), 17, 1e-9);
            EXPECT_NEAR(out.file.item.area.height(), 48, 1e-9);
        }
        EXPECT_NEAR(out.file.item.area.width(), shortcut ? 64 : how == CustomSubmit::Click ? 99.84 : 100, 1e-9);
        ASSERT_TRUE(out.pixels);
        EXPECT_EQ(out.pixels->width, shortcut ? 64 : how == CustomSubmit::Click ? 624 : 625);
        EXPECT_EQ(out.pixels->height, shortcut ? 48 : 300);
        EXPECT_FALSE(g_file_test(Glib::filename_from_utf8(out.file.filename).c_str(), G_FILE_TEST_EXISTS));
    }

    static void exhausted_presets()
    {
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="96" height="48"><rect width="96" height="48"/></svg>)svg"));
        ASSERT_TRUE(doc);
        auto win = std::make_shared<ExportWindow>(*doc, nullptr);
        win->_name.set_text("panel");
        for (int i = 1; i < 7; ++i) win->_formats.add();
        auto rows = win->_formats.recipes();
        ASSERT_EQ(rows.size(), 7u);
        EXPECT_EQ(rows[5].row.format.suffix, "@1.5x");
        EXPECT_EQ(rows[6].row.size.kind, SizeKind::Scale);
        EXPECT_DOUBLE_EQ(rows[6].row.size.value, 1);
        EXPECT_TRUE(rows[6].row.format.suffix.empty());
        EXPECT_EQ(rows[6].options, rows[5].options);
        auto const &outputs = win->_plan.outputs;
        ASSERT_EQ(outputs.size(), 7u);
        ASSERT_TRUE(outputs[6].pixels);
        EXPECT_EQ(outputs[6].pixels->width, 96);
        EXPECT_EQ(Glib::path_get_basename(outputs[0].file.filename), "panel.png");
        EXPECT_EQ(Glib::path_get_basename(outputs[5].file.filename), "panel@1.5x.png");
        EXPECT_EQ(Glib::path_get_basename(outputs[6].file.filename), "panel-2.png");
    }

    static void reopen_named_rows()
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto uuid = g_uuid_string_random();
        auto folder = Glib::build_filename(profile, std::string("named-rows-") + uuid);
        g_free(uuid);
        ASSERT_EQ(g_mkdir(folder.c_str(), 0700), 0);
        auto first = Glib::build_filename(folder, "panel.png");
        auto second = Glib::build_filename(folder, "panel@2x.png");
        auto cleanup = scope_exit([&] {
            g_unlink(first.c_str());
            g_unlink(second.c_str());
            g_rmdir(folder.c_str());
        });
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        Recipe png{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
        auto twice = png;
        twice.row.size.value = 2;
        twice.row.format.suffix = "@2x";
        prefs->setString("/dialogs/export-window/rows", encode_rows({png, twice}));
        prefs->setBool("/dialogs/export-window/open", false);
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="24px" height="12px">
            <defs><view id="board" viewBox="0 0 24 12"/></defs>
            <rect width="24" height="12" fill="red"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->setDocumentFilename(Glib::build_filename(profile, "drawing.svg").c_str());
        doc->ensureUpToDate();
        auto page = doc->getObjectById("board");
        ASSERT_TRUE(page);
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        {
            auto win = std::make_shared<ExportWindow>(*doc, &desktop);
            auto close = scope_exit([&] { win->close_document(); });
            win->_name.set_text("panel");
            win->_folder.set_text(Glib::filename_to_utf8(folder));
            win->present();
            wait_for_paint();
            ASSERT_EQ(win->_plan.outputs.size(), 2u);
            ASSERT_EQ(Glib::filename_from_utf8(win->_plan.outputs[0].file.filename), first);
            ASSERT_EQ(Glib::filename_from_utf8(win->_plan.outputs[1].file.filename), second);
            win->start(false);
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            ASSERT_TRUE(win->advance());
            EXPECT_FALSE(win->advance());
            for (auto const &result : win->_run->results) ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
        }
        ASSERT_FALSE(page->getExportFilename().empty());
        EXPECT_FALSE(Glib::path_is_absolute(page->getExportFilename().raw()));
        auto original = sp_repr_save_buf(doc->getReprDoc());
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->present();
        wait_for_paint();
        EXPECT_EQ(win->_name.get_text(), "panel");
        EXPECT_EQ(win->directory(), Glib::filename_to_utf8(folder));
        ASSERT_EQ(win->_plan.outputs.size(), 2u);
        EXPECT_EQ(Glib::filename_from_utf8(win->_plan.outputs[0].file.filename), first);
        EXPECT_EQ(Glib::filename_from_utf8(win->_plan.outputs[1].file.filename), second);
        EXPECT_EQ(win->_plan.replacements, 2u);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);

        // A different hint may contain the same literal suffix in its name.
        page->setExportFilename(Glib::filename_to_utf8(Glib::build_filename(folder, "logo@2x.png")));
        win->refresh_art();
        EXPECT_EQ(win->_name.get_text(), "logo@2x");
        EXPECT_EQ(win->directory(), Glib::filename_to_utf8(folder));
        page->setExportFilename(Glib::filename_to_utf8(Glib::build_filename(folder, "panel-web.png")));
        win->refresh_art();
        EXPECT_EQ(win->_name.get_text(), "panel-web");
        page->setExportFilename(Glib::filename_to_utf8(Glib::build_filename(profile, "panel@2x.png")));
        win->refresh_art();
        EXPECT_EQ(win->_name.get_text(), "panel@2x");
        EXPECT_EQ(win->directory(), Glib::filename_to_utf8(profile));
        win->_name.set_text("manual");
        win->_folder.set_text(Glib::filename_to_utf8(folder));
        win->refresh_art();
        EXPECT_EQ(win->_name.get_text(), "manual");
        EXPECT_EQ(win->directory(), Glib::filename_to_utf8(folder));
    }

    // Export three objects together at two sizes, then pick one of them. The 1x row used to take the
    // name of the object's 2x file. Two objects share a label, and both folder and name have a dot.
    static void reopen_labelled_objects()
    {
        auto profile = g_getenv("INKSCAPE_PROFILE_DIR");
        if (!profile || !g_path_is_absolute(profile)) GTEST_SKIP() << "Use an isolated test profile";
        auto uuid = g_uuid_string_random();
        auto folder = Glib::build_filename(profile, std::string("icons.v2-") + uuid);
        g_free(uuid);
        ASSERT_EQ(g_mkdir(folder.c_str(), 0700), 0);
        std::vector<std::string> written;
        auto cleanup = scope_exit([&] {
            for (auto const &file : written) g_unlink(file.c_str());
            g_rmdir(folder.c_str());
        });
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        Recipe png{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
        auto twice = png;
        twice.row.size.value = 2;
        twice.row.format.suffix = "@2x";
        prefs->setString("/dialogs/export-window/rows", encode_rows({png, twice}));
        prefs->setBool("/dialogs/export-window/open", false);
        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               width="96px" height="48px">
            <rect id="a" inkscape:label="Arrow" width="16" height="16" fill="red"/>
            <rect id="b" inkscape:label="Star" x="32" width="16" height="16" fill="green"/>
            <rect id="c" inkscape:label="Star" x="64" width="16" height="16" fill="blue"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->setDocumentFilename(Glib::build_filename(profile, "drawing.svg").c_str());
        doc->ensureUpToDate();
        auto a = cast<SPItem>(doc->getObjectById("a"));
        auto b = cast<SPItem>(doc->getObjectById("b"));
        auto c = cast<SPItem>(doc->getObjectById("c"));
        ASSERT_TRUE(a && b && c);
        SPDesktop desktop(doc->getNamedView());
        INKSCAPE.add_desktop(&desktop);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
        for (auto item : {a, b, c}) desktop.getSelection()->add(item);
        {
            auto win = std::make_shared<ExportWindow>(*doc, &desktop);
            auto close = scope_exit([&] { win->close_document(); });
            win->mode(Mode::Selection);
            win->_each.set_active(true);
            win->_name.set_text("set.v2");
            win->_folder.set_text(Glib::filename_to_utf8(folder));
            win->present();
            wait_for_paint();
            ASSERT_EQ(win->_plan.outputs.size(), 6u);
            ASSERT_EQ(win->_plan.replacements, 0u);
            for (auto const &out : win->_plan.outputs) written.push_back(Glib::filename_from_utf8(out.file.filename));
            win->start(false);
            ASSERT_TRUE(win->_busy);
            win->_advance.disconnect();
            for (unsigned i = 1; i < 6; ++i) ASSERT_TRUE(win->advance());
            EXPECT_FALSE(win->advance());
            for (auto const &result : win->_run->results) ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
        }
        auto hinted = [](SPItem *item, char const *leaf) {
            return Glib::path_get_basename(item->getExportFilename().raw()) == leaf;
        };
        ASSERT_TRUE(hinted(a, "set.v2-Arrow@2x.png"));
        if (hinted(b, "set.v2-Star@2x-2.png")) std::swap(b, c);
        ASSERT_TRUE(hinted(b, "set.v2-Star@2x.png"));
        ASSERT_TRUE(hinted(c, "set.v2-Star@2x-2.png"));

        desktop.getSelection()->set(a);
        auto win = std::make_shared<ExportWindow>(*doc, &desktop);
        auto close = scope_exit([&] { win->close_document(); });
        win->mode(Mode::Selection);
        auto expect = [&](char const *name, unsigned replacements) {
            SCOPED_TRACE(name);
            EXPECT_EQ(win->_name.get_text().raw(), std::string(name));
            EXPECT_EQ(win->directory(), Glib::filename_to_utf8(folder));
            ASSERT_EQ(win->_plan.outputs.size(), 2u);
            for (unsigned i = 0; i < 2; ++i) {
                auto const &out = win->_plan.outputs[i];
                EXPECT_EQ(Glib::path_get_basename(out.file.filename), std::string(name) + (i ? "@2x.png" : ".png"));
                ASSERT_TRUE(out.pixels);
                EXPECT_EQ(out.pixels->width, i ? 32 : 16);
            }
            EXPECT_EQ(win->_plan.replacements, replacements);
        };
        expect("set.v2-Arrow", 2);
        // Exporting only the arrow saves its name as the batch name. The others keep theirs.
        doc->getRoot()->setAttribute("inkscape:export-batch-name", "set.v2-Arrow");
        desktop.getSelection()->set(b);
        win->refresh_art();
        expect("set.v2-Star", 2);
        // Its 1x file was numbered the same way. The 2x name is new, so neither star loses a file.
        desktop.getSelection()->set(c);
        win->refresh_art();
        expect("set.v2-Star-2", 1);
        // Two objects go back to the drawing's own name.
        desktop.getSelection()->add(a);
        win->refresh_art();
        EXPECT_EQ(win->_name.get_text(), "set.v2");
    }

    static void use_drawing_defaults()
    {
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        constexpr auto key = "/dialogs/export-window/rows";
        prefs->setDouble("/dialogs/export/defaultxdpi/value", 300);
        auto first = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               width="100px" height="50px">
            <defs><view id="a" viewBox="0 0 100 50"/><view id="b" viewBox="120 0 100 50"/></defs>
            <rect id="hint" width="20" height="20" inkscape:export-xdpi="333"/>
          </svg>)svg"));
        auto second = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="64px" height="64px"><rect width="64" height="64"/></svg>)svg"));
        ASSERT_TRUE(first && second);
        first->ensureUpToDate();
        second->ensureUpToDate();
        SPDesktop a(first->getNamedView());
        SPDesktop b(second->getNamedView());
        INKSCAPE.add_desktop(&a);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&a); });
        auto original = sp_repr_save_buf(first->getReprDoc());
        auto show = [](SPDocument &doc, SPDesktop &desktop) {
            auto win = std::make_shared<ExportWindow>(doc, &desktop);
            win->set_default_size(860, 840);
            win->present();
            wait_for_paint();
            return win;
        };
        auto toggle = [](ExportWindow &win) {
            ASSERT_TRUE(win._formats.defaults.get_sensitive());
            g_signal_emit_by_name(win._formats.defaults.gobj(), "clicked");
        };
        auto suffix = [](ExportWindow &win) {
            return dynamic_cast<Gtk::Entry *>(UI::for_each_descendant(win._formats, [](Gtk::Widget &w) {
                auto entry = dynamic_cast<Gtk::Entry *>(&w);
                return entry && entry->get_placeholder_text() == _("Suffix") ? UI::ForEachResult::_break
                                                                             : UI::ForEachResult::_continue;
            }));
        };
        auto dpi = [](ExportWindow &win, double expected) {
            ASSERT_FALSE(win._plan.outputs.empty());
            auto const &out = win._plan.outputs.front();
            ASSERT_TRUE(out.pixels);
            EXPECT_EQ(out.extension, ".png");
            EXPECT_DOUBLE_EQ(out.pixels->dpi, expected);
        };
        // Older versions remembered an untouched PNG 1x like an explicit choice.
        Recipe png{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
        ASSERT_TRUE(lookup(png.id));
        png.options = read_options(*lookup(png.id));
        auto legacy = encode_rows({png});
        prefs->setString(key, legacy);
        {
            auto win = show(*first, a);
            dpi(*win, 96);
            auto &button = win->_formats.defaults;
            ASSERT_TRUE(button.get_mapped());
            EXPECT_TRUE(button.get_focusable());
            EXPECT_GE(button.get_height(), 36);
            EXPECT_LE(win->get_width(), 860);
            int width = win->get_width();
            win->_grid.tick(1, false);
            win->_name.set_text("my-file");
            win->_folder.set_text("my-folder");
            win->_picker.setColor(Colors::Color(0x2468ac80));
            win->_colour.set_active(3);
            toggle(*win);
            wait_for_paint();
            EXPECT_EQ(win->get_width(), width);
            EXPECT_EQ(win->_mode, Mode::Pages);
            EXPECT_EQ(win->_tiles.count(), 1u);
            EXPECT_EQ(win->_name.get_text(), "my-file");
            EXPECT_EQ(win->_folder.get_text(), "my-folder");
            EXPECT_EQ(win->background(), 0x2468ac80u);
            dpi(*win, 300);
            auto hint = cast<SPItem>(first->getObjectById("hint"));
            ASSERT_TRUE(hint);
            a.getSelection()->set(hint);
            win->mode(Mode::Selection);
            dpi(*win, 333);
            win->mode(Mode::Pages);
            win->refresh_art();
            dpi(*win, 300);
            EXPECT_EQ(win->_tiles.count(), 1u);
            EXPECT_EQ(prefs->getString(key).raw(), legacy);
            win->close_document();
            EXPECT_FALSE(prefs->hasPref(key));
            auto fresh = show(*first, a);
            EXPECT_FALSE(fresh->_formats.defaults.get_sensitive());
            dpi(*fresh, 300);
            fresh->close_document();
            EXPECT_FALSE(prefs->hasPref(key));
        }
        auto web = png;
        web.row.size = {SizeKind::Width, 500};
        web.row.format.suffix = "-web";
        auto custom = encode_rows({web, png});
        prefs->setString(key, custom);
        {
            auto win = show(*first, a);
            ASSERT_EQ(encode_rows(win->_formats.recipes()), custom);
            auto entry = suffix(*win);
            ASSERT_TRUE(entry && entry->grab_focus());
            toggle(*win);
            wait_for_paint();
            EXPECT_TRUE(win->_formats.defaults.has_focus());
            dpi(*win, 300);
            toggle(*win);
            EXPECT_EQ(encode_rows(win->_formats.recipes()), custom);
            toggle(*win);
            entry = suffix(*win);
            ASSERT_TRUE(entry);
            entry->set_text("-new");
            EXPECT_EQ(prefs->getString(key).raw(), custom);
            win->close_document();
        }
        auto saved = prefs->getString(key).raw();
        auto chosen = decode_rows(saved);
        ASSERT_EQ(chosen.size(), 1u);
        EXPECT_EQ(chosen[0].row.format.suffix, "-new");
        // A newer explicit save wins even when the user chose identical bytes.
        for (auto text : {"-new", "-other"}) {
            auto older = show(*first, a);
            toggle(*older);
            auto newer = show(*second, b);
            auto entry = suffix(*newer);
            ASSERT_TRUE(entry);
            entry->set_text("-temporary");
            entry->set_text(text);
            auto expected = encode_rows(newer->_formats.recipes());
            if (std::string_view(text) == "-new") EXPECT_EQ(expected, saved);
            newer->close_document();
            older->close_document();
            EXPECT_EQ(prefs->getString(key).raw(), expected);
        }
        EXPECT_EQ(sp_repr_save_buf(first->getReprDoc()), original);
    }

    // The window isn't shown and the settings dialog isn't opened. Values are checked rather than wording.
    static void lossy_pdf_rows()
    {
        constexpr auto id = "org.inkscape.output.pdf.capypdf";
        auto ext = lookup(id);
        if (!ext || !ext->get_param_optiongroup("downsampleRgb", nullptr) ||
            !ext->get_param_optiongroup("downsampleGray", nullptr)) {
            GTEST_SKIP() << "This build can't reduce PNGs in a PDF";
        }
        auto restore = Preferences::get()->temporaryPreferences();
        auto const previous = read_options(*ext);
        auto writer = scope_exit([&] { apply_options(*ext, previous); });
        apply_options(*ext, {{"textToPath", "embed"}, {"downsampleRgb", "150"}, {"downsampleGray", "off"},
                             {"jpegRgb", "off"}, {"jpegGray", "off"}});
        auto const current = read_options(*ext);

        // Without its own options a row takes the writer's.
        Recipe const inherited{{{".pdf", "", 96, false}, {}}, id, {}};
        auto lossless = inherited;
        lossless.options = current;
        lossless.options["downsampleRgb"] = "off";
        auto configured = lossless;
        configured.options["downsampleGray"] = "96";
        std::vector<std::string> gray{"96"};
        if (ext->get_param_optiongroup("jpegGray", nullptr)) {
            configured.options["jpegGray"] = "80";
            gray.push_back("80");
        }
        auto latex = configured;
        latex.options["textToPath"] = "LaTeX";

        auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="64px" height="64px">
            <rect width="64" height="64"/>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto win = std::make_shared<ExportWindow>(*doc, nullptr);
        auto close = scope_exit([&] { win->close_document(); });
        set_theme(*win, true);
        win->_formats.reset({inherited, configured, lossless, latex});
        std::vector<Gtk::Widget *> rows;
        UI::for_each_descendant(win->_formats, [&](Gtk::Widget &w) {
            if (w.has_css_class("format-row")) rows.push_back(&w);
            return UI::ForEachResult::_continue;
        });
        ASSERT_EQ(rows.size(), 4u);

        // No values means no cue.
        auto expect = [&](unsigned i, std::vector<std::string> const &values) {
            SCOPED_TRACE(i);
            auto cue = dynamic_cast<Gtk::Label *>(UI::find_widget_by_name(*rows[i], "ExportLossyPdf", false));
            auto button = dynamic_cast<Gtk::Button *>(UI::find_widget_by_name(*rows[i], "ExportFormatSettings", false));
            ASSERT_TRUE(cue && button);
            EXPECT_EQ(cue->get_visible(), !values.empty());
            EXPECT_FALSE(cue->get_text().empty());
            if (values.empty()) EXPECT_EQ(button->get_tooltip_text(), _("Format settings"));
            else EXPECT_TRUE(button->get_sensitive());
            for (auto const &value : values) {
                EXPECT_NE(cue->get_tooltip_text().raw().find(value), std::string::npos) << value;
                EXPECT_NE(button->get_tooltip_text().raw().find(value), std::string::npos) << value;
            }
        };
        expect(0, {"150"});
        expect(1, gray);
        expect(2, {});
        expect(3, {});

        // The cue only describes the rows.
        auto const recipes = win->_formats.recipes();
        ASSERT_EQ(recipes.size(), 4u);
        EXPECT_EQ(recipes[0].options, current);
        EXPECT_EQ(recipes[1].options, configured.options);
        EXPECT_EQ(recipes[2].options, lossless.options);
        EXPECT_EQ(recipes[3].options, latex.options);

        auto height = [&](unsigned i) {
            int natural = 0;
            gtk_widget_measure(GTK_WIDGET(rows[i]->gobj()), GTK_ORIENTATION_VERTICAL, -1, nullptr, &natural, nullptr,
                               nullptr);
            return natural;
        };
        EXPECT_GT(height(0), 0);
        EXPECT_EQ(height(0), height(2));

        auto format = dynamic_cast<Gtk::ComboBoxText *>(UI::for_each_descendant(*rows[0], [&](Gtk::Widget &w) {
            auto combo = dynamic_cast<Gtk::ComboBoxText *>(&w);
            return combo && combo->get_active_id() == id ? UI::ForEachResult::_break : UI::ForEachResult::_continue;
        }));
        ASSERT_TRUE(format);
        ASSERT_TRUE(format->set_active_id(SP_MODULE_KEY_RASTER_PNG));
        expect(0, {});
        ASSERT_TRUE(format->set_active_id(id));
        expect(0, {"150"});
        EXPECT_EQ(win->_formats.recipes()[0].options, current);
    }

    static void defaults()
    {
        auto prefs = Preferences::get();
        auto restore = prefs->temporaryPreferences();
        constexpr char dpi_pref[] = "/dialogs/export/defaultxdpi/value";
        constexpr char rows_pref[] = "/dialogs/export-window/rows";
        prefs->remove(dpi_pref);
        prefs->remove(rows_pref);
        auto plain = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="72pt" height="36pt">
            <rect width="96" height="48"/>
          </svg>)svg"));
        auto marked = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
               width="72pt" height="36pt" inkscape:export-xdpi="144">
            <sodipodi:namedview inkscape:export-bgcolor="#2468ac80"/>
            <rect id="hint" width="32" height="32" inkscape:export-xdpi="333"/>
            <rect id="other" x="40" width="32" height="32"/>
          </svg>)svg"));
        ASSERT_TRUE(plain && marked);
        plain->ensureUpToDate();
        marked->ensureUpToDate();
        SPDesktop a(plain->getNamedView());
        SPDesktop b(marked->getNamedView());
        INKSCAPE.add_desktop(&a);
        auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&a); });
        auto const original = sp_repr_save_buf(marked->getReprDoc());
        auto const blank = sp_repr_save_buf(plain->getReprDoc());
        auto expect_size = [](ExportWindow &window, SizeKind kind, double value) {
            auto rows = window._formats.recipes();
            ASSERT_EQ(rows.size(), 1u);
            EXPECT_EQ(rows[0].row.size.kind, kind);
            EXPECT_DOUBLE_EQ(rows[0].row.size.value, value);
            ASSERT_EQ(window._plan.outputs.size(), 1u);
            ASSERT_TRUE(window._plan.outputs[0].pixels);
            EXPECT_DOUBLE_EQ(window._plan.outputs[0].pixels->dpi, kind == SizeKind::Scale ? 72 * value : value);
        };
        {
            auto win = std::make_shared<ExportWindow>(*plain, &a);
            expect_size(*win, SizeKind::Scale, 1);
            EXPECT_EQ(win->background(), 0xffffff00u);
            win->remember();
            EXPECT_FALSE(prefs->hasPref(dpi_pref));
            EXPECT_FALSE(prefs->hasPref(rows_pref));
        }
        prefs->setDouble(dpi_pref, 300);
        {
            auto win = std::make_shared<ExportWindow>(*plain, &a);
            expect_size(*win, SizeKind::Dpi, 300);
            win->remember();
            EXPECT_FALSE(prefs->hasPref(rows_pref));
        }
        {
            auto win = std::make_shared<ExportWindow>(*marked, &b);
            win->present();
            wait_for_paint();
            expect_size(*win, SizeKind::Scale, 2);
            EXPECT_EQ(win->background(), 0x2468ac80u);
            EXPECT_TRUE(win->_picker.get_mapped());
            auto hint = cast<SPItem>(marked->getObjectById("hint"));
            auto other = cast<SPItem>(marked->getObjectById("other"));
            ASSERT_TRUE(hint && other);
            b.getSelection()->set(hint);
            win->mode(Mode::Selection);
            expect_size(*win, SizeKind::Dpi, 333);
            b.getSelection()->set(other);
            win->refresh_art();
            expect_size(*win, SizeKind::Scale, 2);
            b.getSelection()->set(hint);
            win->refresh_art();
            auto size = dynamic_cast<Gtk::ComboBoxText *>(UI::for_each_descendant(win->_formats, [](Gtk::Widget &w) {
                auto combo = dynamic_cast<Gtk::ComboBoxText *>(&w);
                return combo && combo->get_active_text() == _("DPI") ? UI::ForEachResult::_break
                                                                    : UI::ForEachResult::_continue;
            }));
            ASSERT_TRUE(size);
            size->set_active(4); // 3x
            win->_colour.set_active(2); // black
            win->mode(Mode::Document);
            expect_size(*win, SizeKind::Scale, 3);
            EXPECT_EQ(win->background(), 0x000000ffu);
            win->close_document();
            EXPECT_FALSE(win->get_visible());
            EXPECT_TRUE(prefs->hasPref(rows_pref));
            EXPECT_EQ(sp_repr_save_buf(marked->getReprDoc()), original);
        }
        {
            auto win = std::make_shared<ExportWindow>(*plain, &a);
            expect_size(*win, SizeKind::Scale, 3);
            EXPECT_EQ(win->background(), 0xffffff00u);
            EXPECT_FALSE(win->_picker.get_visible());
            EXPECT_EQ(sp_repr_save_buf(plain->getReprDoc()), blank);
        }
        {
            auto win = std::make_shared<ExportWindow>(*marked, &b);
            win->mode(Mode::Selection);
            expect_size(*win, SizeKind::Scale, 3);
            EXPECT_EQ(win->background(), 0x2468ac80u);
        }
        EXPECT_DOUBLE_EQ(prefs->getDouble(dpi_pref), 300);
    }

    // A hit test misses GTK undershoots. Compare the actual last 32 pixels
    // of each scroller with a second render suppressing their decoration.
    static void verify_edges(GtkWidget *child, GtkWidget *root, int width, int height,
                             std::vector<guchar> const &a, std::vector<guchar> const &b)
    {
        if (GTK_IS_SCROLLED_WINDOW(child) && gtk_widget_get_mapped(child)) {
            graphene_rect_t box;
            ASSERT_TRUE(gtk_widget_compute_bounds(child, root, &box));
            int end = box.origin.y + box.size.height;
            for (int y = std::max(0, end - 32); y < std::min(end, height); ++y) {
                int changed = 0;
                for (int x = std::max(0, int(box.origin.x)); x < std::min(width, int(box.origin.x + box.size.width)); ++x) {
                    int i = (y * width + x) * 4;
                    if (!std::equal(a.data() + i, a.data() + i + 4, b.data() + i)) ++changed;
                }
                ASSERT_LT(changed, 10) << "Decorations cover the last row at y=" << y;
            }
        }
        for (auto w = gtk_widget_get_first_child(child); w; w = gtk_widget_get_next_sibling(w)) {
            verify_edges(w, root, width, height, a, b);
        }
    }

    void capture(ExportWindow &win, std::string const &folder, std::string const &prefix)
    {
        auto render = [&]() -> GdkTexture * {
            // Wait for layout, paint and the thumbnail idle queue. Bound the wait.
            auto context = Glib::MainContext::get_default();
            for (int frame = 0; frame < 25; ++frame) {
                for (int i = 0; i < 30 && context->iteration(false); ++i) {}
                g_usleep(6000);
            }
            auto widget = GTK_WIDGET(win.gobj());
            auto paintable = gtk_widget_paintable_new(widget);
            auto snapshot = gtk_snapshot_new();
            auto w = gtk_widget_get_width(widget);
            auto h = gtk_widget_get_height(widget);
            gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), w, h);
            g_object_unref(paintable);
            auto node = gtk_snapshot_free_to_node(snapshot);
            if (!node) return nullptr;
            auto renderer = gtk_native_get_renderer(GTK_NATIVE(widget));
            graphene_rect_t bounds;
            graphene_rect_init(&bounds, 0, 0, w, h);
            auto image = gsk_renderer_render_texture(renderer, node, &bounds);
            gsk_render_node_unref(node);
            return image;
        };
        auto save = [&](std::string const &state) {
            SCOPED_TRACE(prefix + state);
            auto image = render();
            ASSERT_TRUE(image);
            auto path = Glib::build_filename(folder, prefix + state + ".png");
            EXPECT_TRUE(gdk_texture_save_to_png(image, path.c_str())) << path;
            if (state == "ready" || state == "forty" || state == "many-rows-and-clashes" || state == "stacked-bottom") {
                auto provider = gtk_css_provider_new();
                gtk_css_provider_load_from_string(provider,
                    "undershoot.bottom { background: transparent; box-shadow: none; border: none; }");
                auto display = gtk_widget_get_display(GTK_WIDGET(win.gobj()));
                gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_USER + 10);
                auto clean = render();
                gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(provider));
                g_object_unref(provider);
                ASSERT_TRUE(clean);
                auto width = gdk_texture_get_width(image);
                auto height = gdk_texture_get_height(image);
                ASSERT_EQ(width, gdk_texture_get_width(clean));
                ASSERT_EQ(height, gdk_texture_get_height(clean));
                std::vector<guchar> a(width * height * 4), b(a.size());
                gdk_texture_download(image, a.data(), width * 4);
                gdk_texture_download(clean, b.data(), width * 4);
                g_object_unref(clean);
                verify_edges(GTK_WIDGET(win.gobj()), GTK_WIDGET(win.gobj()), width, height, a, b);
            }
            g_object_unref(image);
            if (state == "missing-folder") {
                EXPECT_EQ(win._plan.state, State::MissingFolder);
            } else {
                EXPECT_EQ(win.directory(), Glib::filename_to_utf8(folder));
                EXPECT_NE(win._plan.state, State::MissingFolder);
            }
        };
        Recipe png{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
        auto twice = png;
        twice.row.size.value = 2;
        twice.row.format.suffix = "@2x";
        Recipe pdf{{{".pdf", "", 96, false}, {}}, "org.inkscape.output.pdf.capypdf", {}};
        std::vector<Recipe> rows{png, twice, pdf};
        auto boards = win.candidates();
        ASSERT_EQ(boards.size(), 5u);
        boards[2].checked = boards[4].checked = false;
        auto display = [&](std::vector<Tile> tiles) {
            win._tiles = {};
            win._tiles.replace(Mode::Pages, std::move(tiles));
            win._grid.refresh(win._tiles, 96, [&](auto const &tile) { return win.render(tile); });
            win.update_plan();
        };
        win._folder.set_text(Glib::filename_to_utf8(folder));
        win._name.set_text("autumn-sale");
        win._formats.reset(rows);
        win._after.set_active(true);
        display(boards);
        win.present();
        save("ready");
        EXPECT_EQ(win._plan.state, State::Ready);
        EXPECT_TRUE(win._export.get_sensitive());
        EXPECT_EQ(win._plan.outputs.size(), 7u);
        EXPECT_EQ(win._plan.replacements, 1u);
        EXPECT_TRUE(win._choices.at(Mode::Pages)->grab_focus());
        for (unsigned i = 0; i < 5 && !win._all.has_focus(); ++i) {
            EXPECT_TRUE(win.child_focus(Gtk::DirectionType::TAB_FORWARD));
        }
        EXPECT_TRUE(win._all.has_focus());
        auto web = png;
        auto print = png;
        auto separate = pdf;
        if (lookup("org.inkscape.raster.jpg_output")) {
            web.id = "org.inkscape.raster.jpg_output";
            web.options["quality"] = "90";
        }
        if (lookup("org.inkscape.raster.tiff_output")) print.id = "org.inkscape.raster.tiff_output";
        web.row.size = {SizeKind::Width, 1200};
        web.row.format.suffix = "-web";
        print.row.size = {SizeKind::Dpi, 300};
        print.row.format.suffix = "-print";
        separate.row.format.one_pdf = false;
        win._formats.reset({web, print, separate});
        win.update_plan();
        save("exact-sizes");
        EXPECT_EQ(win._plan.outputs.size(), 9u);
        win._formats.reset(rows);
        win._tiles.all(false);
        win._grid.ticks();
        win.update_plan();
        save("nothing-ticked");
        win.mode(Mode::Selection);
        save("nothing-selected");
        win.mode(Mode::Pages);
        auto many = boards;
        for (int i = 5; i < 40; ++i) {
            auto t = boards[i % 5];
            t.item.id = t.item.label = "Artboard " + std::to_string(i + 1);
            many.push_back(t);
        }
        display(many);
        save("forty");
        for (auto const &tile : win._tiles.tiles()) EXPECT_FALSE(win._grid.thumbnails.needs(tile));
        win._grid.tick(4, false);
        win._name.set_text("another-name");
        for (auto const &tile : win._tiles.tiles()) EXPECT_FALSE(win._grid.thumbnails.needs(tile));
        win._name.set_text("autumn-sale");
        auto unusual = boards;
        unusual[0].item.label = "A very long name with a distinguishing part at the end 001";
        unusual[1].item.area = Geom::Rect::from_xywh(1200, 0, 3, 1920);
        display(unusual);
        save("long-and-thin");
        display(boards);
        win._formats.reset(std::vector<Recipe>(10, png));
        win.update_plan();
        save("many-rows-and-clashes");
        win._formats.reset(rows);
        win._folder.set_text(Glib::filename_to_utf8(Glib::build_filename(folder, "not-created")));
        save("missing-folder");
        win._folder.set_text(Glib::filename_to_utf8(folder));
        unusual = boards;
        unusual[0].missing = true;
        display(unusual);
        save("missing-picture");
        display(boards);
        win._run = std::make_unique<ExportRun>(win._plan);
        win._busy = true;
        win._halves.set_sensitive(false);
        win._progress.set_visible(true);
        win._progress.set_fraction(2.5 / 7);
        win._after.set_visible(false);
        win._export.set_label("Cancel");
        win.status("Writing 3 of 7 · autumn-sale-Square.png");
        save("writing");
        for (auto &result : win._run->results) result.outcome = Outcome::Written;
        win.finish();
        save("finished");
        win._run->results[0] = {Outcome::Failed, "Disk full", {}};
        win._run->results[2] = {Outcome::Failed, "Folder is read only", {}};
        win.finish();
        save("some-failed");
        if (win._narrow) {
            auto adj = win._outer.get_vadjustment();
            adj->set_value(adj->get_upper());
            save("stacked-bottom");
        }
        win.hide();
    }
};

TEST(ExportWindowPictures, PreviewFiltersAndBackground)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::previews();
}

TEST(ExportWindowPictures, StableTileGeometry)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::stable_tile_geometry();
}

TEST(ExportWindowPictures, TickedPageResolution)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::ticked_page_resolution();
}

TEST(ExportWindowPictures, TargetFilenames)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::target_filenames();
}

TEST(ExportWindowPictures, CustomAreaShortcut)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::custom_area_shortcut();
}

TEST(ExportWindowPictures, CustomAreaLengthExpressions)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::custom_area_shortcut(WindowPictures::CustomSubmit::Expression);
}

TEST(ExportWindowPictures, CustomAreaPrecisionAndClick)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::custom_area_shortcut(WindowPictures::CustomSubmit::Converted);
    WindowPictures::custom_area_shortcut(WindowPictures::CustomSubmit::Click);
}

TEST(ExportWindowPictures, ExhaustedPresets)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::exhausted_presets();
}

TEST(ExportWindowPictures, ReopenNamedRows)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::reopen_named_rows();
}

TEST(ExportWindowPictures, ReopenLabelledObjects)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::reopen_labelled_objects();
}

TEST(ExportWindowPictures, UseDrawingDefaults)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::use_drawing_defaults();
}

TEST(ExportWindowPictures, LossyPdfRowsAreLabelled)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::lossy_pdf_rows();
}

TEST(ExportWindowPictures, PdfRowsWarnBeforeOmittingMarksOrBleed)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    constexpr auto id = "org.inkscape.output.pdf.capypdf";
    auto ext = lookup(id);
    if (!ext) GTEST_SKIP() << "The PDF writer is unavailable";
    auto const original = read_options(*ext);
    Recipe document{{{".pdf", "", 96, false}, {}}, id, original};
    document.options["textToPath"] = "embed";
    document.options["usePageBleed"] = "true";
    document.options["bleedLeft"] = "2.50"; // Saved but inactive while using document bleed.
    for (auto key : {"downsampleRgb", "downsampleGray", "jpegRgb", "jpegGray"}) document.options[key] = "off";
    auto const marks = {"trimMarks", "bleedMarks", "registrationMarks", "colourBars", "pageInformation"};
    for (auto key : marks) document.options[key] = "false";
    auto custom = document;
    custom.options["usePageBleed"] = "false";
    auto trim = custom;
    for (auto key : {"bleedTop", "bleedRight", "bleedBottom", "bleedLeft"}) trim.options[key] = "0.00";
    auto both = custom;
    both.options["bleedMarks"] = "true";
    bool const lossy = ext->get_param_optiongroup("downsampleGray", nullptr);
    if (lossy) both.options["downsampleGray"] = "150";
    auto latex = both;
    latex.options["textToPath"] = "LaTeX";

    ExportFormatRows rows;
    Gtk::Window window;
    window.set_child(rows);
    auto check = [&](Recipe const &recipe, Glib::ustring const &expected, bool reduced = false) {
        rows.reset({recipe});
        auto note = dynamic_cast<Gtk::Label *>(UI::find_widget_by_name(rows, "ExportPdfOmissions", false));
        auto button = dynamic_cast<Gtk::Button *>(UI::find_widget_by_name(rows, "ExportFormatSettings", false));
        auto loss = dynamic_cast<Gtk::Label *>(UI::find_widget_by_name(rows, "ExportLossyPdf", false));
        ASSERT_TRUE(note && button && loss);
        rows.describe({}, Mode::Pages);
        EXPECT_FALSE(note->get_visible());
        auto const pages = button->get_tooltip_text();
        for (auto mode : {Mode::Selection, Mode::Layers, Mode::Document, Mode::Custom}) {
            SCOPED_TRACE(static_cast<int>(mode));
            rows.describe({}, mode);
            EXPECT_EQ(note->get_visible(), !expected.empty());
            if (expected.empty()) {
                EXPECT_EQ(button->get_tooltip_text().raw(), pages.raw());
            } else {
                // Check the exact translated UTF-8, independent of the host's collation rules.
                EXPECT_EQ(note->get_text().raw(), expected.raw());
                EXPECT_TRUE(note->has_css_class("alert"));
                EXPECT_FALSE(note->get_tooltip_text().empty());
                EXPECT_TRUE(button->get_tooltip_text().find(note->get_tooltip_text()) != Glib::ustring::npos);
            }
        }
        EXPECT_EQ(loss->get_visible(), reduced);
        if (reduced) EXPECT_TRUE(button->get_tooltip_text().find("150") != Glib::ustring::npos);
        rows.describe({}, Mode::Pages);
        EXPECT_FALSE(note->get_visible());
        EXPECT_EQ(button->get_tooltip_text().raw(), pages.raw());
        EXPECT_EQ(rows.recipes().front().options, recipe.options);
    };
    check(document, {});
    check(trim, {});
    check(latex, {});
    check(custom, _("No custom bleed"));
    for (auto key : marks) {
        SCOPED_TRACE(key);
        auto marked = document;
        marked.options[key] = "true";
        check(marked, _("No printer’s marks"));
    }
    check(both, _("No marks or custom bleed"), lossy);
    // The regular format panel is 490 pixels wide. Its existing loss notice still fits beside the warning.
    rows.describe({}, Mode::Selection);
    auto note = dynamic_cast<Gtk::Label *>(UI::find_widget_by_name(rows, "ExportPdfOmissions", false));
    auto loss = dynamic_cast<Gtk::Label *>(UI::find_widget_by_name(rows, "ExportLossyPdf", false));
    ASSERT_TRUE(note && loss);
    window.set_default_size(490, 460);
    window.present();
    for (bool dark : {false, true}) {
        set_theme(window, dark);
        gtk_test_widget_wait_for_draw(GTK_WIDGET(window.gobj()));
        EXPECT_TRUE(note->get_mapped() && !note->get_layout()->is_ellipsized());
        if (lossy) EXPECT_TRUE(loss->get_mapped() && !loss->get_layout()->is_ellipsized());
    }
    EXPECT_EQ(read_options(*ext), original);
}

TEST(ExportWindowPictures, ClosedRowListsLeaveTheWheelToScrolling)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    ExportFormatRows rows;
    Recipe const png{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
    rows.reset({png});
    Gtk::Window window;
    window.set_child(rows);
    window.present();
    gtk_test_widget_wait_for_draw(GTK_WIDGET(window.gobj()));
    std::vector<Gtk::ComboBoxText *> combos;
    UI::for_each_descendant(rows, [&](Gtk::Widget &w) {
        if (auto combo = dynamic_cast<Gtk::ComboBoxText *>(&w)) combos.push_back(combo);
        return UI::ForEachResult::_continue;
    });
    ASSERT_EQ(combos.size(), 2u);
    for (auto combo : combos) {
        ASSERT_TRUE(combo->get_mapped() && combo->is_sensitive());
        auto widget = GTK_WIDGET(combo->gobj());
        auto controllers = gtk_widget_observe_controllers(widget);
        auto cleanup = scope_exit([&] { g_object_unref(controllers); });
        unsigned wheels = 0;
        for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            auto item = g_list_model_get_item(controllers, i);
            auto unref = scope_exit([&] { g_object_unref(item); });
            if (!GTK_IS_EVENT_CONTROLLER_SCROLL(item)) continue;
            ++wheels;
            EXPECT_EQ(gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(item)), GTK_PHASE_NONE);
        }
        EXPECT_GT(wheels, 0u);
        // The keyboard's move action still reaches both lists.
        auto const before = combo->get_active_row_number();
        ASSERT_GE(before, 0);
        g_signal_emit_by_name(widget, "move-active", before ? GTK_SCROLL_STEP_UP : GTK_SCROLL_STEP_DOWN);
        EXPECT_NE(combo->get_active_row_number(), before);
    }
}

TEST(ExportWindowPictures, DefaultsAndDocumentHints)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::defaults();
}

TEST(ExportWindowPictures, BackgroundWriteAndUndo)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::background_write();
}

TEST(ExportWindowPictures, RetryAfterEdit)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::retry_after_edit();
}

TEST(ExportWindowPictures, RetryKeepsDrawingHint)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    WindowPictures::retry_keeps_drawing_hint();
}

TEST(ExportWindowPictures, BothThemesAndWidths)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP() << "Set PROOF_SHOW_WINDOWS=1 to take pictures";
    setup_pictures();
    auto temp = g_dir_make_tmp("proof-export-pictures-XXXXXX", nullptr);
    ASSERT_TRUE(temp);
    std::string folder(temp);
    g_free(temp);
    g_print("Export pictures in %s\n", folder.c_str());
    Glib::file_set_contents(Glib::build_filename(folder, "autumn-sale-Poster.png"), "existing");
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
     width="1080px" height="1350px" viewBox="0 0 1080 1350">
  <defs>
    <view id="a" inkscape:label="Poster" viewBox="0 0 1080 1350"/>
    <view id="b" inkscape:label="Story" viewBox="1200 0 1080 1920"/>
    <view id="c" inkscape:label="Banner" viewBox="2400 0 1920 600"/>
    <view id="d" inkscape:label="Square" viewBox="4500 0 1080 1080"/>
    <view id="e" inkscape:label="Label" viewBox="5700 0 600 400"/>
  </defs>
  <rect width="1080" height="1350" fill="#ffe9d2"/>
  <circle cx="540" cy="530" r="280" fill="#ff781b"/>
  <rect x="1200" width="1080" height="1920" fill="#fff0f4"/>
  <circle cx="1740" cy="790" r="280" fill="#da3670"/>
  <rect x="2400" width="1920" height="600" fill="#e6efff"/>
  <circle cx="3360" cy="225" r="150" fill="#2167ff"/>
  <rect x="4500" width="1080" height="1080" fill="#281f39"/>
  <circle cx="5040" cy="440" r="280" fill="#ffc000"/>
  <rect x="5700" width="600" height="400" fill="white"/>
  <circle cx="6000" cy="160" r="105" fill="#128989"/>
  <path d="M170 1090h740M1370 1550h740M2690 485h1340M5800 320h400" stroke="#191919" stroke-width="45"/>
  <path d="M4670 890h740" stroke="white" stroke-width="95"/>
</svg>)svg"));
    ASSERT_TRUE(doc);
    for (bool dark : {false, true}) {
        for (int width : {1180, 860}) {
            auto win = std::make_shared<ExportWindow>(*doc, nullptr);
            set_theme(*win, dark);
            win->set_default_size(width, 1000);
            WindowPictures().capture(*win, folder, std::string(dark ? "dark-" : "light-") + std::to_string(width) + "-");
        }
    }
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

namespace Inkscape::UI::Dialog {

static void set_picture_theme(bool dark)
{
    g_object_set(gtk_settings_get_default(), "gtk-theme-name", "Adwaita",
#if GTK_CHECK_VERSION(4, 20, 0)
                 "gtk-interface-color-scheme", dark ? GTK_INTERFACE_COLOR_SCHEME_DARK : GTK_INTERFACE_COLOR_SCHEME_LIGHT, nullptr);
#else
                 "gtk-application-prefer-dark-theme", dark, nullptr);
#endif
}

static void wait_for_paint()
{
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 30; ++i) {
        for (int n = 0; n < 30 && context->iteration(false); ++n) {}
        g_usleep(7000);
    }
}

// GTK shows a button pressed for a moment before a keyboard activation clicks it.
template <typename Ready>
static bool wait_until(Ready const &ready)
{
    for (int i = 0; i < 10 && !ready(); ++i) wait_for_paint();
    return ready();
}

static GdkTexture *paint_picture(GtkWidget *root)
{
    auto w = gtk_widget_get_width(root);
    auto h = gtk_widget_get_height(root);
    auto paintable = gtk_widget_paintable_new(root);
    auto shot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(shot), w, h);
    g_object_unref(paintable);
    auto node = gtk_snapshot_free_to_node(shot);
    if (!node) return nullptr;
    graphene_rect_t bounds;
    graphene_rect_init(&bounds, 0, 0, w, h);
    auto texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(root)), node, &bounds);
    gsk_render_node_unref(node);
    return texture;
}

// Drive the real selection and notebook without sending any input.
class PaintTabPictures {
public:
    static void edit_ink(SPDesktop &desktop, SPGradient *tint, SPGradient *full)
    {
        auto doc = desktop.getDocument();
        auto selected = cast<SPItem>(doc->getObjectById("other"));
        ASSERT_TRUE(selected);
        desktop.getSelection()->set(selected);
        DialogBase panel("/dialogs/swatches", "Swatches");
        panel.setDesktop(&desktop);
        Gtk::Window window;
        ColorItem tile(tint, &panel);
        tile.set_size_request(48, 32);
        window.set_child(tile);
        window.present();
        auto editor = []() -> Gtk::Dialog * {
            for (auto top : Gtk::Window::list_toplevels()) {
                if (top->get_name() == "InkDefinitionDialog") return dynamic_cast<Gtk::Dialog *>(top);
            }
            return nullptr;
        };
        auto close = scope_exit([&] {
            if (auto dlg = editor()) dlg->response(Gtk::ResponseType::CANCEL);
            window.unset_child();
            window.close();
        });
        wait_for_paint();
        ASSERT_TRUE(tile.get_focusable());
        ASSERT_TRUE(tile.grab_focus());
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        auto const full_id = std::string(full->getId());
        auto const tint_id = std::string(tint->getId());

        // Open the document swatch menu from the keyboard, without sending input.
        auto controllers = gtk_widget_observe_controllers(tile.gobj());
        auto cleanup = scope_exit([&] { g_object_unref(controllers); });
        gboolean handled = false;
        for (guint i = 0; !handled && i < g_list_model_get_n_items(controllers); ++i) {
            auto key = g_list_model_get_item(controllers, i);
            if (GTK_IS_EVENT_CONTROLLER_KEY(key)) {
                g_signal_emit_by_name(key, "key-pressed", GDK_KEY_F10, 0u, GDK_SHIFT_MASK, &handled);
            }
            g_object_unref(key);
        }
        ASSERT_TRUE(handled);
        wait_for_paint();
        ASSERT_TRUE(gtk_widget_activate_action(tile.gobj(), "color-item.edit", nullptr));
        wait_for_paint();

        auto draft = [&](Gtk::Dialog &dlg) {
            auto const initial = sp_repr_save_buf(doc->getReprDoc());
            EXPECT_EQ(dlg.get_transient_for(), &window);
            EXPECT_TRUE(dlg.get_modal());
            auto scope = part<Gtk::Label>(dlg, "InkDefinitionScope");
            ASSERT_TRUE(scope && scope->get_mapped() && !scope->get_text().empty());
            auto apply = dlg.get_widget_for_response(Gtk::ResponseType::APPLY);
            ASSERT_TRUE(apply);
            EXPECT_FALSE(apply->get_sensitive());
            auto cyan = dynamic_cast<Widget::InkSpinButton *>(UI::for_each_descendant(dlg, [](Gtk::Widget &w) {
                auto spin = dynamic_cast<Widget::InkSpinButton *>(&w);
                return spin && std::abs(spin->get_value() - 80) < .001 ? UI::ForEachResult::_break
                                                                       : UI::ForEachResult::_continue;
            }));
            ASSERT_TRUE(cyan); // 80% in the full ink, 30% in the clicked 37.5% tint.
            cyan->set_value(35);
            EXPECT_TRUE(apply->get_sensitive());
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), initial);
        };
        ASSERT_TRUE(editor());
        ASSERT_NO_FATAL_FAILURE(draft(*editor()));
        editor()->response(Gtk::ResponseType::CANCEL);
        wait_for_paint();
        EXPECT_FALSE(editor());
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        EXPECT_FALSE(DocumentUndo::undo(doc));

        tile.action_edit();
        wait_for_paint();
        ASSERT_TRUE(editor());
        ASSERT_NO_FATAL_FAILURE(draft(*editor()));
        editor()->response(Gtk::ResponseType::APPLY);
        wait_for_paint();
        ASSERT_FALSE(editor());
        auto check = [&](double c) {
            for (auto const &id : {full_id, tint_id}) {
                auto swatch = doc->getObjectById(id);
                ASSERT_TRUE(swatch);
                auto ink = SpotInk::read(swatch->getRepr());
                ASSERT_TRUE(ink);
                EXPECT_EQ(ink->name, "Lake & <Foil>");
                EXPECT_DOUBLE_EQ(ink->tint, id == full_id ? 1 : .375);
                EXPECT_NEAR(ink->alternate[0], c, 1e-5);
                EXPECT_EQ(ink->alternate[1], .4004); // Untouched by the cyan edit.
            }
            EXPECT_EQ(desktop.getSelection()->singleItem(), selected);
            EXPECT_FALSE(selected->style->fill.isPaintserver());
        };
        check(.35);
        ASSERT_TRUE(DocumentUndo::undo(doc));
        wait_for_paint();
        check(.8);
        EXPECT_FALSE(DocumentUndo::undo(doc));

        // A replacement drawing can even contain an identical swatch with the same XML id.
        auto replacement = SPDocument::createNewDocFromMem(std::string_view(before.raw()));
        ASSERT_TRUE(replacement && replacement->getObjectById(tint_id));
        tile.action_edit();
        wait_for_paint();
        ASSERT_TRUE(editor());
        ASSERT_NO_FATAL_FAILURE(draft(*editor()));
        desktop.getSelection()->clear();
        desktop.setDocument(replacement.get());
        auto restore = scope_exit([&] { if (desktop.getDocument() != doc) desktop.setDocument(doc); });
        auto unchanged = sp_repr_save_buf(replacement->getReprDoc());
        EXPECT_FALSE(editor()->get_widget_for_response(Gtk::ResponseType::APPLY)->get_sensitive());
        editor()->response(Gtk::ResponseType::APPLY);
        ASSERT_TRUE(editor());
        EXPECT_EQ(sp_repr_save_buf(replacement->getReprDoc()), unchanged);
        editor()->response(Gtk::ResponseType::CANCEL);
        desktop.setDocument(doc);
        desktop.getSelection()->set(selected);
        check(.8);

        // Both members still agree. The new value has the same ordinary
        // CSS spelling as the old one, but it invalidates the open draft.
        tile.action_edit();
        wait_for_paint();
        ASSERT_TRUE(editor());
        ASSERT_NO_FATAL_FAILURE(draft(*editor()));
        for (auto const &id : {full_id, tint_id}) {
            doc->getObjectById(id)->getRepr()->setAttribute("proof:ink-alternate", "device-cmyk(.8 .4003 .2 .1)");
        }
        auto const changed = sp_repr_save_buf(doc->getReprDoc());
        editor()->response(Gtk::ResponseType::APPLY);
        wait_for_paint();
        ASSERT_TRUE(editor());
        EXPECT_FALSE(editor()->get_widget_for_response(Gtk::ResponseType::APPLY)->get_sensitive());
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), changed);
        editor()->response(Gtk::ResponseType::CANCEL);
        wait_for_paint();

        // The document gains a subtle same-name contradiction while the draft is open.
        tile.action_edit();
        wait_for_paint();
        ASSERT_TRUE(editor());
        ASSERT_NO_FATAL_FAILURE(draft(*editor()));
        auto collision = Colors::Color(Colors::Space::Type::CMYK, {.8005, .4, .2, .1});
        doc->getObjectById(full_id)->getRepr()->setAttribute("proof:ink-alternate", collision.toString(false));
        auto const conflict = sp_repr_save_buf(doc->getReprDoc());
        editor()->response(Gtk::ResponseType::APPLY);
        wait_for_paint();
        ASSERT_TRUE(editor());
        EXPECT_FALSE(editor()->get_widget_for_response(Gtk::ResponseType::APPLY)->get_sensitive());
        editor()->response(Gtk::ResponseType::CANCEL);
        EXPECT_FALSE(tile.edit_ink());
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), conflict);
        ColorItem library(collision, &panel, true);
        EXPECT_FALSE(library.edit_ink());
        ColorItem gradient(cast<SPGradient>(doc->getObjectById("ramp")), &panel);
        EXPECT_FALSE(gradient.edit_ink());
    }

    static void swatches(SPDesktop &desktop, SPGradient *swatch)
    {
        auto doc = desktop.getDocument();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item);
        auto original = getGradient(item, FOR_STROKE);
        ASSERT_TRUE(original);
        ASSERT_EQ(original, getGradient(item, FOR_FILL));

        Gtk::Window window;
        FillAndStroke panel;
        panel.setDesktop(&desktop);
        window.set_child(panel);
        auto close = scope_exit([&] { window.unset_child(); window.close(); });
        window.set_default_size(390, 650);
        window.present();
        panel._notebook.set_current_page(1);
        desktop.getSelection()->set(item);
        wait_for_paint();

        // The automatic first stop isn't a swatch target. Pick the middle
        // handle through the real GTK gesture without moving the mouse.
        auto stops = dynamic_cast<Widget::GradientWithStops *>(
            UI::find_widget_by_name(*panel._stroke_switch, "GradientEdit", true));
        ASSERT_TRUE(stops && stops->get_mapped());
        ASSERT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        auto pick = [&](bool space = false) {
            auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(stops->gobj()));
            auto cleanup = scope_exit([&] { g_object_unref(controllers); });
            for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
                auto controller = g_list_model_get_item(controllers, i);
                auto unref = scope_exit([&] { g_object_unref(controller); });
                if (space) {
                    if (!GTK_IS_EVENT_CONTROLLER_KEY(controller)) continue;
                    gboolean handled = FALSE;
                    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_space, 0u, 0u, &handled);
                    if (handled) break;
                    continue;
                }
                if (!GTK_IS_GESTURE_CLICK(controller)) continue;
                double x = stops->get_width() / 2.;
                double y = stops->get_height() - 2.;
                g_signal_emit_by_name(controller, "pressed", 1, x, y);
                g_signal_emit_by_name(controller, "released", 1, x, y);
                break;
            }
            wait_for_paint();
        };
        pick();
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        Colors::Color copper(Colors::Space::Type::CMYK, {0, .5, 1, 0});
        copper.setName("Copper");
        ColorItem library(copper, &panel, true, .375);
        ColorItem existing(swatch, &panel);
        copper.setName("Copper & <Foil>");
        ColorItem hover(copper, &panel, true);
        auto check_tip = [&](char const *action) {
            hover.on_motion_enter();
            EXPECT_EQ(hover.get_tooltip_text().raw(), std::string("Copper & <Foil>\n") + action);
            hover.on_motion_leave();
            EXPECT_EQ(hover.get_tooltip_text().raw().find(action), std::string::npos);
        };
        check_tip("Assign ink to the selected stroke gradient stop");
        library.on_click(false);
        wait_for_paint();
        auto check = [&](char const *name, double tint) {
            auto edited = getGradient(item, FOR_STROKE);
            ASSERT_TRUE(edited);
            EXPECT_NE(edited, original);
            EXPECT_EQ(getGradient(item, FOR_FILL), original);
            auto middle = sp_get_nth_stop(edited->getVector(), 1);
            ASSERT_TRUE(middle);
            auto ink = Widget::stop_ink(middle);
            ASSERT_TRUE(ink);
            EXPECT_EQ(ink->name, name);
            EXPECT_DOUBLE_EQ(ink->tint, tint);
            EXPECT_NEAR(middle->getColor().getOpacity(), .25, 1e-5);
            EXPECT_FALSE(Widget::stop_ink(sp_get_nth_stop(original, 1)));
        };
        check("Copper", .375);
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        existing.on_click(false);
        wait_for_paint();
        check("Lake", .5);
        ASSERT_TRUE(DocumentUndo::undo(doc));
        wait_for_paint();
        check("Copper", .375);
        ASSERT_TRUE(DocumentUndo::undo(doc));
        wait_for_paint();
        EXPECT_EQ(getGradient(item, FOR_STROKE), original);

        // A newly selected item can share the exact same stop and gradient.
        // It must never inherit the editor's previous swatch target.
        desktop.getSelection()->set(item);
        wait_for_paint();
        pick();
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        panel._notebook.set_current_page(0);
        wait_for_paint();
        panel._notebook.set_current_page(1);
        wait_for_paint();
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        check_tip("Set fill to this spot ink");
        // Restoring keyboard focus alone is passive. Emit Space directly
        // on the widget's key controller, without sending desktop input.
        ASSERT_TRUE(stops->grab_focus());
        ASSERT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        pick(true);
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        gtk_window_set_focus(window.gobj(), nullptr);
        ASSERT_TRUE(stops->grab_focus());
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));

        // A floating panel may keep focus while the canvas selects and
        // then releases the same stop. Neither event restores a panel pick.
        pick();
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        desktop.emit_gradient_stop_selected(sp_get_nth_stop(original, 1));
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        desktop.emit_gradient_stop_selected(nullptr);
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        check_tip("Set fill to this spot ink");

        pick(true);
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        panel.set_visible(false);
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        panel.set_visible(true);
        wait_for_paint();
        ASSERT_TRUE(stops->grab_focus());
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        pick(true);
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        desktop.setTool("/tools/select");
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        pick();
        ASSERT_TRUE(Widget::GradientEditor::focused_ink_editor(&desktop));
        desktop.getSelection()->set(doc->getObjectById("other"));
        wait_for_paint();
        EXPECT_FALSE(Widget::GradientEditor::focused_ink_editor(&desktop));
        auto image = cast<SPImage>(doc->getObjectById("photo"));
        ASSERT_TRUE(image);
        desktop.getSelection()->set(image);
        wait_for_paint();
        ASSERT_FALSE(Widget::picture_ink(image));
        check_tip("Assign ink to an embedded grey picture");
        existing.on_click(false);
        wait_for_paint();
        auto ink = Widget::picture_ink(image);
        ASSERT_TRUE(ink);
        EXPECT_EQ(ink->name, "Lake");
        EXPECT_DOUBLE_EQ(ink->tint, .5);
        EXPECT_FALSE(Widget::stop_ink(sp_get_nth_stop(original, 1)));
        ASSERT_TRUE(DocumentUndo::undo(doc));
        wait_for_paint();
        EXPECT_FALSE(Widget::picture_ink(image));
    }

    template <typename T>
    static T *part(Gtk::Widget &parent, char const *name)
    {
        return dynamic_cast<T *>(UI::find_widget_by_name(parent, name, false));
    }

    // The gradient page has a button of the same name for its stops.
    static Gtk::Button *tint_button(Gtk::Widget &paint_switch)
    {
        auto editor = UI::find_widget_by_name(paint_switch, "SwatchEditor", false);
        return editor ? part<Gtk::Button>(*editor, "InkTintButton") : nullptr;
    }

    // The dialog that can still apply a tint, if there is one.
    static Widget::InkTintDialog *tint_dialog()
    {
        for (auto window : Gtk::Window::list_toplevels()) {
            auto dialog = dynamic_cast<Widget::InkTintDialog *>(window);
            if (dialog && dialog->waiting()) return dialog;
        }
        return nullptr;
    }

    static void click(Gtk::Button *button)
    {
        ASSERT_TRUE(button);
        g_signal_emit_by_name(button->gobj(), "clicked");
        wait_for_paint();
    }

    // Both objects are filled and stroked with this one swatch, a 50% tint.
    static void tints(SPDesktop &desktop, SPGradient *swatch)
    {
        auto doc = desktop.getDocument();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        auto other = cast<SPItem>(doc->getObjectById("other"));
        ASSERT_TRUE(item && other);
        // The panel opens on an object that is selected already.
        desktop.getSelection()->set(item);

        Gtk::Window window;
        FillAndStroke panel;
        panel.setDesktop(&desktop);
        window.set_child(panel);
        auto close = scope_exit([&] { window.unset_child(); window.close(); });
        window.set_default_size(390, 650);
        window.present();
        panel._notebook.set_current_page(0);
        wait_for_paint();
        auto fill = tint_button(*panel._fill_switch);
        auto stroke = tint_button(*panel._stroke_switch);
        ASSERT_TRUE(fill && stroke);
        for (bool dark : {true, false}) {
            SCOPED_TRACE(dark ? "dark" : "light");
            set_picture_theme(dark);
            wait_for_paint();
            ASSERT_TRUE(fill->get_mapped());
            EXPECT_TRUE(fill->is_sensitive());
            EXPECT_TRUE(fill->get_focusable());
            auto root = GTK_WIDGET(window.gobj());
            graphene_rect_t box;
            ASSERT_TRUE(gtk_widget_compute_bounds(GTK_WIDGET(fill->gobj()), root, &box));
            EXPECT_GE(box.origin.x, 0);
            EXPECT_LE(box.origin.x + box.size.width, gtk_widget_get_width(root));
        }
        EXPECT_NE(fill->get_tooltip_text().raw(), stroke->get_tooltip_text().raw());

        auto check = [&](double fill_tint, double stroke_tint) {
            auto tint = [](SPItem *painted, PaintTarget target) {
                auto server = getGradient(painted, target);
                auto ink = server ? SpotInk::read(server->getRepr()) : std::nullopt;
                return ink && ink->name == "Lake" ? ink->tint : -1.;
            };
            EXPECT_NEAR(tint(item, FOR_FILL), fill_tint, 1e-6);
            EXPECT_NEAR(tint(item, FOR_STROKE), stroke_tint, 1e-6);
            EXPECT_EQ(getGradient(item, FOR_FILL) == swatch, fill_tint == .5);
            EXPECT_EQ(getGradient(item, FOR_STROKE) == swatch, stroke_tint == .5);
            EXPECT_NEAR(item->style->fill_opacity.as_double(), .25, 1e-5);
            // Every other use of the swatch stays, and so does the swatch.
            EXPECT_EQ(getGradient(other, FOR_FILL), swatch);
            EXPECT_EQ(getGradient(other, FOR_STROKE), swatch);
            EXPECT_NEAR(tint(other, FOR_FILL), .5, 1e-9);
        };
        // Get the number the dialog starts with, and leave it again.
        auto shown = [&](Gtk::Button *button) {
            click(button);
            auto dialog = tint_dialog();
            if (!dialog) return std::string("no dialog");
            auto text = part<Gtk::Entry>(*dialog, "InkTintValue")->get_text().raw();
            click(part<Gtk::Button>(*dialog, "InkTintCancel"));
            EXPECT_FALSE(dialog->waiting());
            EXPECT_FALSE(dialog->get_visible());
            return std::string(text);
        };

        check(.5, .5);
        auto const original = sp_repr_save_buf(doc->getReprDoc());
        click(fill);
        auto dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        EXPECT_TRUE(dialog->get_mapped());
        EXPECT_EQ(dialog->get_transient_for(), &window);
        part<Gtk::Scale>(*dialog, "InkTintSlider")->set_value(10);
        EXPECT_EQ(part<Gtk::Entry>(*dialog, "InkTintValue")->get_text().raw(), "10");
        click(part<Gtk::Button>(*dialog, "InkTintCancel"));
        EXPECT_FALSE(dialog->waiting());
        EXPECT_FALSE(dialog->get_visible());
        EXPECT_EQ(shown(fill), "50");
        // The tint it already has is no change, and no undo step.
        click(fill);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        click(part<Gtk::Button>(*dialog, "InkTintApply"));
        EXPECT_FALSE(dialog->get_visible());
        EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_FALSE(DocumentUndo::undo(doc));

        // With the keyboard: activate the button, type a number, and press Enter in it.
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(fill->gobj())));
        ASSERT_TRUE(wait_until([] { return tint_dialog() != nullptr; }));
        dialog = tint_dialog();
        auto value = part<Gtk::Entry>(*dialog, "InkTintValue");
        ASSERT_TRUE(value);
        value->set_text("62");
        auto text = gtk_editable_get_delegate(GTK_EDITABLE(value->gobj()));
        ASSERT_TRUE(text);
        g_signal_emit_by_name(text, "activate");
        ASSERT_TRUE(wait_until([&] { return !dialog->waiting(); }));
        wait_for_paint();
        EXPECT_FALSE(dialog->get_visible());
        check(.62, .5);
        EXPECT_TRUE(fill->get_mapped());
        EXPECT_EQ(shown(fill), "62");
        // One step only. The list following to the new swatch would have added another.
        ASSERT_TRUE(DocumentUndo::undo(doc));
        wait_for_paint();
        check(.5, .5);
        EXPECT_EQ(shown(fill), "50");
        EXPECT_FALSE(DocumentUndo::undo(doc));
        ASSERT_TRUE(DocumentUndo::redo(doc));
        wait_for_paint();
        check(.62, .5);
        EXPECT_EQ(shown(fill), "62");

        panel._notebook.set_current_page(1);
        wait_for_paint();
        ASSERT_TRUE(stroke->get_mapped());
        click(stroke);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("20");
        click(part<Gtk::Button>(*dialog, "InkTintApply"));
        EXPECT_FALSE(dialog->get_visible());
        check(.62, .2);
        ASSERT_TRUE(DocumentUndo::undo(doc));
        wait_for_paint();
        check(.62, .5);

        // Another object was selected in between, although this one is again.
        auto refused = [&](Widget::InkTintDialog *stale) {
            auto const before = sp_repr_save_buf(doc->getReprDoc());
            stale->response(Gtk::ResponseType::APPLY);
            EXPECT_FALSE(stale->waiting());
            EXPECT_TRUE(stale->get_visible());
            EXPECT_EQ(part<Gtk::Label>(*stale, "InkTintMessage")->get_text().raw(), Widget::InkTintDialog::changed().raw());
            EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
            click(part<Gtk::Button>(*stale, "InkTintCancel"));
            EXPECT_FALSE(stale->get_visible());
        };
        click(stroke);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("20");
        desktop.getSelection()->set(other);
        desktop.getSelection()->set(item);
        EXPECT_FALSE(dialog->waiting());
        refused(dialog);
        EXPECT_TRUE(stroke->get_mapped());

        // The stroke got another paint behind the dialog.
        std::string const paint = other->getAttribute("stroke");
        click(stroke);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("20");
        item->getRepr()->setAttribute("stroke", "#00ff00");
        doc->ensureUpToDate();
        refused(dialog);
        EXPECT_FALSE(stroke->get_mapped());
        item->getRepr()->setAttribute("stroke", paint);
        doc->ensureUpToDate();
        wait_for_paint();
        EXPECT_TRUE(stroke->get_mapped());
        check(.62, .5);

        // Two objects with the very same stroke are not one.
        desktop.getSelection()->add(other);
        wait_for_paint();
        EXPECT_FALSE(stroke->get_mapped());
        desktop.getSelection()->set(doc->getObjectById("flat"));
        wait_for_paint();
        EXPECT_FALSE(stroke->get_mapped());
        desktop.getSelection()->set(item);
        wait_for_paint();
        EXPECT_TRUE(stroke->get_mapped());

        // Other panels show paints that aren't the object's own, such as a query's copy with the same swatch.
        auto extra = Widget::PaintSwitch::create(true, true);
        extra->set_document(doc);
        extra->set_desktop(&desktop);
        auto button = tint_button(*extra);
        ASSERT_TRUE(button);
        SPStyle query(doc);
        sp_desktop_query_style(&desktop, &query, QUERY_STYLE_PROPERTY_STROKE);
        ASSERT_TRUE(query.getFillOrStroke(false)->isPaintserver());
        extra->set_mode(Widget::PaintMode::Swatch);
        extra->update_from_paint(*query.getFillOrStroke(false));
        EXPECT_FALSE(button->get_visible());
        auto const &own = *item->style->getFillOrStroke(false);
        extra->update_from_paint(own);
        EXPECT_TRUE(button->get_visible());

        // Showing the same paint again, as with every move of the object, keeps the dialog. Closing the
        // document or the panel doesn't.
        click(button);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        extra->update_from_paint(own);
        EXPECT_TRUE(dialog->waiting());
        extra->set_document(nullptr);
        EXPECT_FALSE(dialog->waiting());
        EXPECT_FALSE(button->get_visible());
        extra->set_document(doc);
        EXPECT_FALSE(button->get_visible());
        extra->update_from_paint(own);
        click(button);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        extra->set_desktop(nullptr);
        EXPECT_FALSE(dialog->waiting());
        EXPECT_FALSE(button->get_visible());
        // A dialog may supply the selection before the desktop.
        extra->set_desktop(&desktop);
        EXPECT_TRUE(button->get_visible());
        click(button);
        dialog = tint_dialog();
        ASSERT_TRUE(dialog);
        extra->set_mode(Widget::PaintMode::Solid);
        EXPECT_FALSE(dialog->waiting());
        EXPECT_FALSE(button->get_visible());
        extra->set_desktop(nullptr);
        check(.62, .5);
    }

    // A part that has an id in the editor's .ui file, but no widget name.
    static GtkWidget *built(GtkWidget *parent, char const *id, GType type)
    {
        if (g_type_is_a(G_OBJECT_TYPE(parent), type) &&
            !g_strcmp0(gtk_buildable_get_buildable_id(GTK_BUILDABLE(parent)), id)) return parent;
        for (auto child = gtk_widget_get_first_child(parent); child; child = gtk_widget_get_next_sibling(child)) {
            if (auto found = built(child, id, type)) return found;
        }
        return nullptr;
    }

    // Three swatches, each an ink of its own. In the order of the list they fill the objects a, b and c.
    // Every two names share a word that the third one lacks.
    static void filtered(SPDesktop &desktop)
    {
        auto const doc = desktop.getDocument();
        auto const all = [&] {
            std::vector<std::string> ids;
            for (auto swatch : sp_collect_all_swatches(doc)) ids.emplace_back(swatch->getId());
            return ids;
        };
        auto const ids = all();
        ASSERT_EQ(ids.size(), 3u);
        auto const first = ids[0];
        auto const second = ids[1];
        auto const third = ids[2];
        auto const attribute = [&](std::string const &id, char const *name) {
            auto object = doc->getObjectById(id);
            auto value = object ? object->getAttribute(name) : nullptr;
            return std::string(value ? value : "none");
        };
        auto const percent = [&](std::string const &id) {
            auto const name = attribute(id, "proof:ink");
            return std::string(name.starts_with("Rust") ? "62.5%" : name.starts_with("Moss") ? "99.9999%" : "37%");
        };
        std::string without_first;
        for (auto word : {"north", "east", "west"}) {
            auto const has = [&](std::string const &id) {
                return attribute(id, "inkscape:label").find(word) != std::string::npos;
            };
            if (!has(first) && has(second) && has(third)) without_first = word;
        }
        ASSERT_FALSE(without_first.empty());

        desktop.getSelection()->set(doc->getObjectById("b"));
        Gtk::Window window;
        FillAndStroke panel;
        panel.setDesktop(&desktop);
        window.set_child(panel);
        auto close = scope_exit([&] { window.unset_child(); window.close(); });
        window.set_default_size(390, 650);
        window.present();
        panel._notebook.set_current_page(0);
        wait_for_paint();
        auto editor = part<Widget::SwatchEditor>(*panel._fill_switch, "SwatchEditor");
        ASSERT_TRUE(editor && editor->get_mapped());
        auto spot = part<Gtk::CheckButton>(*editor, "SwatchSpotInk");
        auto info = part<Gtk::Label>(*editor, "SwatchSpotInfo");
        ASSERT_TRUE(spot && info);
        auto const parts = GTK_WIDGET(editor->gobj());
        auto const query = built(parts, "search", GTK_TYPE_SEARCH_ENTRY);
        auto const list = built(parts, "gridview", GTK_TYPE_GRID_VIEW);
        auto const name = built(parts, "label", GTK_TYPE_ENTRY);
        auto const remove = built(parts, "delete-btn", GTK_TYPE_BUTTON);
        auto const labels = built(parts, "show-labels", GTK_TYPE_CHECK_BUTTON);
        ASSERT_TRUE(query && list && name && remove && labels);
        auto const root = GTK_WIDGET(window.gobj());
        auto const width = gtk_widget_get_width(root);

        auto const show = [&](char const *object) {
            desktop.getSelection()->set(doc->getObjectById(object));
            wait_for_paint();
        };
        auto const search = [&](std::string const &text) {
            gtk_editable_set_text(GTK_EDITABLE(query), text.c_str());
            wait_for_paint(); // This is longer than the entry waits for more typing.
        };
        // The rows as the list has them, with a star for the selected one.
        auto const rows = [&] {
            auto const text = [](auto &self, GtkWidget *widget) -> std::string {
                if (GTK_IS_LABEL(widget)) return gtk_label_get_text(GTK_LABEL(widget));
                for (auto child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
                    if (auto found = self(self, child); !found.empty()) return found;
                }
                return {};
            };
            std::vector<std::string> result;
            for (auto row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row)) {
                bool const selected = gtk_widget_get_state_flags(row) & GTK_STATE_FLAG_SELECTED;
                result.push_back((selected ? "*" : "") + text(text, row));
            }
            return result;
        };
        auto const listed = [&](std::string const &active, std::string const &hidden = {}) {
            std::vector<std::string> expected;
            for (auto const &id : all()) {
                if (id != hidden) expected.push_back((id == active ? "*" : "") + attribute(id, "inkscape:label"));
            }
            wait_until([&] { return rows() == expected; });
            EXPECT_EQ(rows(), expected) << "Active swatch " << active;
        };
        // Everything below the list is about this swatch, listed or not, and fits the narrow panel.
        auto const shown = [&](std::string const &id) {
            auto const target = editor->get_selected_vector();
            ASSERT_TRUE(target);
            EXPECT_EQ(id, target->getId());
            EXPECT_EQ(attribute(id, "inkscape:label"), gtk_editable_get_text(GTK_EDITABLE(name)));
            EXPECT_TRUE(spot->is_sensitive());
            EXPECT_TRUE(spot->get_active());
            std::string text = info->get_text().raw();
            std::replace(text.begin(), text.end(), ',', '.'); // The locale's decimal separator.
            EXPECT_NE(text.find(percent(id)), std::string::npos) << text;
            graphene_rect_t box;
            ASSERT_TRUE(gtk_widget_compute_bounds(GTK_WIDGET(info->gobj()), root, &box));
            EXPECT_GE(box.origin.x, 0);
            EXPECT_LE(box.origin.x + box.size.width, gtk_widget_get_width(root));
            EXPECT_EQ(gtk_widget_get_width(root), width);
            // The end of the description may be left out, but never a part of the number.
            int needed = 0, height = 0;
            info->create_pango_layout(percent(id) + "…")->get_pixel_size(needed, height);
            EXPECT_LE(needed, info->get_width());
        };
        auto const ink_of = [&](std::string const &id) {
            auto swatch = doc->getObjectById(id);
            if (!swatch) return std::string("gone");
            std::string text;
            for (auto key : {"inkscape:label", "proof:ink", "proof:ink-alternate", "proof:ink-tint"}) {
                text += attribute(id, key) + "; ";
            }
            auto stop = swatch->getRepr()->firstChild();
            auto style = stop ? stop->attribute("style") : nullptr;
            return text + (style ? style : "none");
        };
        auto const painted = [&](char const *object) {
            auto server = getGradient(cast<SPItem>(doc->getObjectById(object)), FOR_FILL);
            auto vector = server ? server->getVector() : nullptr;
            return std::string(vector && vector->getId() ? vector->getId() : "none");
        };
        auto const others = ink_of(second) + ink_of(third);
        auto const others_kept = [&] {
            EXPECT_EQ(others, ink_of(second) + ink_of(third));
            EXPECT_EQ(painted("b"), second);
            EXPECT_EQ(painted("c"), third);
        };
        // Undo can reinsert an attribute in a different position. Compare every node,
        // value and child position, sorting only the attributes on the same element.
        auto const snapshot = [&] {
            std::vector<std::string> result;
            auto visit = [&](auto &self, XML::Node const *node) -> void {
                result.emplace_back(node->name());
                result.emplace_back(node->content() ? node->content() : "");
                auto const start = result.size();
                for (auto const &attr : node->attributeList()) {
                    std::string key = g_quark_to_string(attr.key);
                    result.push_back(key + "=" + node->attribute(key.c_str()));
                }
                std::sort(result.begin() + start, result.end());
                result.emplace_back(">");
                for (auto child = node->firstChild(); child; child = child->next()) self(self, child);
                result.emplace_back("</>");
            };
            visit(visit, doc->getReprDoc()->root());
            return result;
        };
        auto const original = snapshot();
        auto const untouched = [&] {
            EXPECT_EQ(original, snapshot());
            EXPECT_FALSE(DocumentUndo::undo(doc));
        };
        // One step takes back everything, and object a is shown again.
        auto const undone = [&] {
            ASSERT_TRUE(DocumentUndo::undo(doc));
            doc->ensureUpToDate();
            wait_for_paint();
            untouched();
            desktop.getSelection()->clear();
            show("a");
            shown(first);
        };
        auto const rebuild = [&] {
            for (bool with_labels : {false, true}) {
                gtk_check_button_set_active(GTK_CHECK_BUTTON(labels), with_labels);
                wait_for_paint();
                untouched();
            }
        };
        // What GTK does for a click on a row.
        auto const pick = [&](guint row) {
            ASSERT_TRUE(gtk_selection_model_select_item(gtk_grid_view_get_model(GTK_GRID_VIEW(list)), row, TRUE));
            wait_for_paint();
        };

        listed(second);
        shown(second);
        untouched();
        // Without the first row, the place of each swatch among all is that of the next one in the list.
        search(without_first);
        listed(second, first);
        shown(second);
        show("c");
        listed(third, first);
        shown(third);
        show("b");
        listed(second, first);
        shown(second);
        untouched();
        rebuild();
        listed(second, first);
        shown(second);

        // Now the search hides the swatch of the object itself.
        show("a");
        listed({}, first);
        shown(first);
        EXPECT_TRUE(tint_button(*panel._fill_switch)->get_mapped());
        untouched();
        rebuild();
        panel._fill_switch->set_desktop(&desktop); // As when the dialog is attached again.
        wait_for_paint();
        listed({}, first);
        shown(first);
        search({});
        listed(first);
        shown(first);
        untouched();
        search(without_first);
        listed({}, first);
        shown(first);
        untouched();

        // Its controls still change that swatch, and no other.
        gtk_editable_set_text(GTK_EDITABLE(name), "Slate");
        wait_for_paint();
        EXPECT_EQ(attribute(first, "proof:ink"), "Slate");
        EXPECT_EQ(painted("a"), first);
        others_kept();
        undone();
        spot->set_active(false);
        wait_for_paint();
        EXPECT_NE(ink_of(first), "gone");
        EXPECT_EQ(attribute(first, "proof:ink"), "none");
        EXPECT_EQ(painted("a"), first);
        others_kept();
        undone();
        ASSERT_TRUE(gtk_widget_is_sensitive(remove));
        click(Glib::wrap(GTK_BUTTON(remove)));
        EXPECT_EQ(ink_of(first), "gone");
        EXPECT_NE(painted("a"), first);
        others_kept();
        undone();
        listed({}, first);

        // A row picked by the user is assigned, with and without a search.
        pick(0);
        EXPECT_EQ(painted("a"), second);
        listed(second, first);
        shown(second);
        others_kept();
        undone();
        listed({}, first);
        search({});
        listed(first);
        untouched();
        auto const order = all();
        pick(std::find(order.begin(), order.end(), third) - order.begin());
        EXPECT_EQ(painted("a"), third);
        listed(third);
        shown(third);
        others_kept();
        undone();
        listed(first);
    }

    void capture(std::string const &folder, bool dark, SPDesktop &desktop)
    {
        set_picture_theme(dark);
        Gtk::Window window;
        FillAndStroke panel;
        panel.setDesktop(&desktop);
        window.set_title("Fill and Stroke");
        window.set_child(panel);
        window.set_default_size(390, 650);
        window.present();
        auto save = [&](bool stroke, char const *name, char const *id, bool width = false) {
            panel._notebook.set_current_page(width ? 2 : stroke ? 1 : 0);
            if (id) desktop.getSelection()->set(desktop.getDocument()->getObjectById(id));
            else desktop.getSelection()->clear();
            wait_for_paint();
            auto root = GTK_WIDGET(window.gobj());
            int w = gtk_widget_get_width(root);
            int h = gtk_widget_get_height(root);
            auto check = panel._overprint[stroke];
            auto note = panel._warnings[stroke];
            if (width) {
                auto find = [](auto &self, GtkWidget *w) -> GtkWidget * {
                    if (!strcmp(gtk_widget_get_name(w), "printed-stroke")) return w;
                    for (auto c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) {
                        if (auto hit = self(self, c)) return hit;
                    }
                    return nullptr;
                };
                auto label = find(find, root);
                ASSERT_TRUE(label);
                ASSERT_TRUE(gtk_widget_get_mapped(label));
                auto text = gtk_label_get_text(GTK_LABEL(label));
                EXPECT_TRUE(strstr(text, std::string_view(name) == "uneven" ? "Uneven:" : "Mixed")) << text;
                EXPECT_FALSE(pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(label))));
            } else {
                EXPECT_TRUE(check->get_mapped());
                EXPECT_EQ(check->get_active(), std::string_view(name) == "normal" || std::string_view(name) == "warning");
                EXPECT_EQ(check->get_inconsistent(), std::string_view(name) == "mixed");
                EXPECT_EQ(check->get_sensitive(), std::string_view(name) != "disabled");
                EXPECT_EQ(note->get_mapped(), std::string_view(name) == "warning");
                if (note->get_mapped()) {
                    auto layout = gtk_label_get_layout(note->gobj());
                    ASSERT_TRUE(layout);
                    EXPECT_FALSE(pango_layout_is_ellipsized(layout));
                }
                for (auto child : {GTK_WIDGET(check->gobj()), GTK_WIDGET(note->gobj())}) {
                    if (!gtk_widget_get_mapped(child)) continue;
                    graphene_rect_t box;
                    ASSERT_TRUE(gtk_widget_compute_bounds(child, root, &box));
                    EXPECT_LE(box.origin.x + box.size.width, w);
                    EXPECT_LE(box.origin.y + box.size.height, h);
                }
            }
            auto texture = paint_picture(root);
            ASSERT_TRUE(texture);
            auto prefix = std::string(dark ? "dark-" : "light-") + (stroke ? "stroke-" : "fill-");
            auto path = Glib::build_filename(folder, prefix + name + ".png");
            EXPECT_TRUE(gdk_texture_save_to_png(texture, path.c_str()));
            g_object_unref(texture);
        };
        for (bool stroke : {false, true}) {
            save(stroke, "normal", "on");
            save(stroke, "mixed", "pair");
            save(stroke, "disabled", nullptr);
            save(stroke, "warning", "rgb");
        }
        save(true, "uneven", "wide", true);
        save(true, "widths", "widths", true);
        window.unset_child();
        window.close();
    }
};

TEST(PaintTabPictures, EditDocumentInkFromTint)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><linearGradient id="ramp">
          <stop offset="0" stop-color="red"/><stop offset="1" stop-color="blue"/>
        </linearGradient></defs>
        <rect id="other" width="20" height="10" fill="#ffcc00"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    SpotInk::Ink lake{"Lake & <Foil>", Colors::Color(Colors::Space::Type::CMYK, {.8, .4, .2, .1}), .375};
    auto tint = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), lake)));
    lake.tint = 1;
    auto full = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), lake)));
    ASSERT_TRUE(full && tint && full != tint);
    for (auto swatch : {full, tint}) {
        swatch->getRepr()->setAttribute("proof:ink-alternate", "device-cmyk(.8 .4004 .2 .1)");
    }
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    PaintTabPictures::edit_ink(desktop, tint, full);
}

TEST(PaintTabPictures, SpotSwatchTargets)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><radialGradient id="ramp">
          <stop offset=".15" stop-color="red"/>
          <stop offset=".5" stop-color="green" stop-opacity=".25"/>
          <stop offset=".85" stop-color="blue"/>
        </radialGradient></defs>
        <rect id="item" width="40" height="30" fill="url(#ramp)" stroke="url(#ramp)"/>
        <rect id="other" x="50" width="30" height="20" stroke="url(#ramp)"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    SpotInk::Ink const lake{"Lake", Colors::Color(Colors::Space::Type::CMYK, {1, .2, 0, 0}), .5};
    auto id = SpotInk::ensure(doc.get(), lake);
    auto swatch = cast<SPGradient>(doc->getObjectById(id));
    ASSERT_TRUE(swatch);
    auto tiff = samples_tiff(2, 1, std::string_view("\0\xff", 2), 1);
    ASSERT_TRUE(tiff);
    auto pixels = read_tiff(*tiff);
    ASSERT_TRUE(pixels);
    auto png = RetainedSamples::ink_png(*pixels, {"Shadow", Colors::Color(0x000000ff)}, doc.get());
    ASSERT_FALSE(png.empty());
    auto image = doc->getReprDoc()->createElement("svg:image");
    auto encoded = g_base64_encode(reinterpret_cast<guchar const *>(png.data()), png.size());
    image->setAttribute("id", "photo");
    image->setAttribute("href", std::string("data:image/png;base64,") + encoded);
    g_free(encoded);
    RetainedSamples::keep(*image, *tiff, png);
    doc->getReprRoot()->appendChild(image);
    GC::release(image);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister_desktop = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    PaintTabPictures::swatches(desktop, swatch);
}

TEST(PaintTabPictures, SolidSpotTintChangesOnePaint)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs/>
        <rect id="item" width="40" height="30" fill-opacity=".25"/>
        <rect id="other" x="50" width="30" height="20"/>
        <rect id="flat" x="90" width="30" height="20" fill="red" stroke="red"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    SpotInk::Ink const lake{"Lake", Colors::Color(Colors::Space::Type::CMYK, {1, .2, 0, 0}), .5};
    auto const id = SpotInk::ensure(doc.get(), lake);
    auto swatch = cast<SPGradient>(doc->getObjectById(id));
    ASSERT_TRUE(swatch);
    for (auto name : {"item", "other"}) {
        auto node = doc->getObjectById(name)->getRepr();
        node->setAttribute("fill", "url(#" + id + ")");
        node->setAttribute("stroke", "url(#" + id + ")");
    }
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister_desktop = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    PaintTabPictures::tints(desktop, swatch);
}

TEST(PaintTabPictures, FilteredSwatchKeepsItsTarget)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/swatch-editor/show-labels", true);
    prefs->setInt("/swatch-editor/tile-size", 16);
    prefs->setInt("/swatch-editor/list-height", 200);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs/>
        <rect id="a" width="40" height="30"/>
        <rect id="b" x="50" width="30" height="20"/>
        <rect id="c" x="90" width="30" height="20"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const cmyk = Colors::Space::Type::CMYK;
    SpotInk::Ink const rust{"Rust north east", Colors::Color(cmyk, {0, .7, 1, .2}), .625};
    SpotInk::Ink const moss{"Moss north west", Colors::Color(cmyk, {.6, .1, 1, .3}), 1};
    SpotInk::Ink const dusk{"Dusk east west", Colors::Color(cmyk, {.7, .8, .1, .1}), .37};
    SpotInk::ensure(doc.get(), rust);
    auto const almost = SpotInk::ensure(doc.get(), moss);
    SpotInk::ensure(doc.get(), dusk);
    // ensure() takes a tint this close for full ink. The Tint… dialog keeps it.
    doc->getObjectById(almost)->getRepr()->setAttribute("proof:ink-tint", "0.999999");
    auto const swatches = sp_collect_all_swatches(doc.get());
    ASSERT_EQ(swatches.size(), 3u);
    int n = 0;
    for (auto name : {"a", "b", "c"}) {
        auto const paint = std::string("fill:url(#") + swatches[n++]->getId() + ");fill-opacity:.25";
        doc->getObjectById(name)->getRepr()->setAttribute("style", paint);
    }
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister_desktop = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    PaintTabPictures::filtered(desktop);
}

TEST(TextToolbarPictures, CharacterLines)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' width='240' height='100'>"
        "<text id='type' x='20' y='40'>A<tspan text-decoration-line='line-through'>BC</tspan>D</text></svg>"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("type"));
    ASSERT_TRUE(item);
    // No mounted canvas or scrollbars on this isolated desktop.
    auto prefs = Preferences::get();
    auto scroll = prefs->getInt("/options/autoscrolldistance/value", 0);
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    auto restore = scope_exit([&] { prefs->setInt("/options/autoscrolldistance/value", scroll); });
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    desktop.getSelection()->set(item);
    desktop.setTool("/tools/text");
    auto tool = SP_TEXT_CONTEXT(desktop.getTool());
    ASSERT_TRUE(tool && tool->textItem() == item);
    Gtk::Window window;
    Toolbar::TextToolbar toolbar;
    toolbar.setDesktop(&desktop);
    window.set_child(toolbar);
    auto close = scope_exit([&] {
        window.unset_focus();
        toolbar.setDesktop(nullptr);
        desktop.setTool("/tools/select");
        window.unset_child();
        window.close();
    });
    window.set_default_size(1800, 96);
    window.present();
    wait_for_paint();
    auto find = [&](char const *name) {
        return dynamic_cast<Gtk::ToggleButton *>(UI::find_widget_by_name(toolbar, name, true));
    };
    auto underline = find("TextUnderline");
    auto strike = find("TextStrikethrough");
    ASSERT_TRUE(underline && strike);
    for (auto button : {underline, strike}) {
        EXPECT_TRUE(button->get_mapped());
        EXPECT_TRUE(button->get_focusable());
        EXPECT_FALSE(button->get_focus_on_click());
        EXPECT_FALSE(button->get_tooltip_text().empty());
    }
    auto select = [&](int a, int b) {
        auto layout = te_get_layout(item);
        tool->text_sel_start = layout->charIndexToIterator(a);
        tool->text_sel_end = layout->charIndexToIterator(b);
        desktop.emit_text_cursor_moved(tool);
    };
    auto click = [](Gtk::ToggleButton *button) {
        g_signal_emit_by_name(button->gobj(), "clicked");
        wait_for_paint();
    };
    auto mixed = [](Gtk::ToggleButton *button) {
        return bool(gtk_widget_get_state_flags(GTK_WIDGET(button->gobj())) & GTK_STATE_FLAG_INCONSISTENT);
    };
    auto original = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    select(3, 1);
    ASSERT_TRUE(strike->get_active());
    ASSERT_FALSE(underline->get_active());
    click(underline);
    EXPECT_TRUE(underline->get_active() && strike->get_active());
    EXPECT_FALSE(item->style->text_decoration_line.underline);
    select(0, 4);
    EXPECT_TRUE(mixed(underline) && mixed(strike));
    click(strike);
    EXPECT_TRUE(strike->get_active() && !mixed(strike));
    EXPECT_TRUE(mixed(underline));
    EXPECT_TRUE(item->style->text_decoration_line.line_through);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(item->style->text_decoration_line.line_through);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
}

TEST(TextToolbarPictures, HebrewReadingOrder)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    // Exercise the actual marked stories produced by the native reader.
    auto roundtrip = [](SPDocument *source) -> std::unique_ptr<SPDocument> {
        namespace Native = Inkscape::Extension::Internal::AiNative;
        source->ensureUpToDate();
        auto written = Native::write_records(source);
        if (!written.refused.empty()) {
            ADD_FAILURE() << written.refused.front();
            return {};
        }
        std::string error;
        auto ai = Native::read(written.records, error);
        EXPECT_TRUE(ai) << error;
        if (!ai) return {};
        auto result = Native::build(*ai, error);
        EXPECT_TRUE(result) << error;
        return result ? std::move(result->document) : nullptr;
    };
    auto seed = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" width="320" height="120">
        <text x="140" y="30" xml:space="preserve"
          style="font-family:Arial;font-size:16px;direction:ltr;unicode-bidi:bidi-override">&#x5d0;&#x5d1;&#x5d2;&#x5d3;</text>
        <text x="140" y="80" xml:space="preserve"
          style="font-family:Arial;font-size:16px;text-anchor:middle;direction:ltr;unicode-bidi:bidi-override">&#x5d0;&#x5d1;&#x5d2;&#x5d3;</text>
      </svg>)svg"));
    ASSERT_TRUE(seed);
    auto doc = roundtrip(seed.get());
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto stories = doc->getObjectsByElement("text");
    ASSERT_EQ(stories.size(), 2u);
    auto item = cast<SPText>(stories[0]);
    auto other = cast<SPText>(stories[1]);
    ASSERT_TRUE(item && other);
    ASSERT_TRUE(item->firstChild() && other->firstChild());
    auto anchor = [](SPText *story) { return story->firstChild()->style->text_anchor.computed; };
    if (anchor(item) == SP_CSS_TEXT_ANCHOR_MIDDLE) std::swap(item, other);
    ASSERT_EQ(anchor(item), SP_CSS_TEXT_ANCHOR_START);
    ASSERT_EQ(anchor(other), SP_CSS_TEXT_ANCHOR_MIDDLE);
    auto center = [](SPText *story) {
        auto &layout = story->layout;
        auto bounds = layout.characterBoundingBox(layout.begin());
        for (int i = 1; i < 4; ++i) bounds.unionWith(layout.characterBoundingBox(layout.charIndexToIterator(i)));
        return bounds.midpoint().x();
    };
    auto const start_center = center(item);
    auto const middle_center = center(other);
    auto direction = [](SPText *story) {
        auto &layout = story->layout;
        auto x = [&](int i) { return layout.characterBoundingBox(layout.charIndexToIterator(i)).midpoint().x(); };
        return x(3) - x(0);
    };
    ASSERT_GT(direction(item), 0);
    auto const letters = sp_te_get_string_multiline(item);
    EXPECT_STREQ(item->getAttribute("proof:ai-text-composer"), "latin");
    auto prefs = Preferences::get();
    auto scroll = prefs->getInt("/options/autoscrolldistance/value", 0);
    prefs->setInt("/options/autoscrolldistance/value", -1000);
    auto restore = scope_exit([&] { prefs->setInt("/options/autoscrolldistance/value", scroll); });
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    desktop.getSelection()->set(item);
    desktop.setTool("/tools/text");
    auto tool = SP_TEXT_CONTEXT(desktop.getTool());
    ASSERT_TRUE(tool && tool->textItem() == item);
    Gtk::Window window;
    Toolbar::TextToolbar toolbar;
    toolbar.setDesktop(&desktop);
    window.set_child(toolbar);
    auto close = scope_exit([&] {
        window.unset_focus();
        toolbar.setDesktop(nullptr);
        desktop.setTool("/tools/select");
        window.unset_child();
        window.close();
    });
    window.set_default_size(1800, 96);
    window.present();
    wait_for_paint();
    auto rtl = dynamic_cast<Gtk::ToggleButton *>(UI::find_widget_by_name(toolbar, "TextDirectionRTL", false));
    ASSERT_TRUE(rtl);
    auto select = [&](int a, int b) {
        tool->text_sel_start = item->layout.charIndexToIterator(a);
        tool->text_sel_end = item->layout.charIndexToIterator(b);
        desktop.emit_text_cursor_moved(tool);
    };
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    select(3, 1);
    auto const ordinary = rtl->get_tooltip_text().raw();
    EXPECT_EQ(ordinary, _("Right to left text"));
    select(2, 2);
    auto const repair = rtl->get_tooltip_text().raw();
    EXPECT_EQ(repair, _("Right to left text — restore Hebrew reading order"));
    EXPECT_NE(repair, ordinary);
    select(4, 0);
    EXPECT_EQ(rtl->get_tooltip_text().raw(), repair);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    g_signal_emit_by_name(rtl->gobj(), "clicked");
    wait_for_paint();
    EXPECT_EQ(rtl->get_tooltip_text().raw(), ordinary);
    EXPECT_EQ(sp_te_get_string_multiline(item), letters);
    EXPECT_LT(direction(item), 0);
    EXPECT_NEAR(center(item), start_center, .01);
    EXPECT_GT(direction(other), 0);
    EXPECT_STREQ(item->getAttribute("proof:ai-text-composer"), "middle-eastern");
    EXPECT_STREQ(other->getAttribute("proof:ai-text-composer"), "latin");
    EXPECT_EQ(item->style->unicode_bidi.computed, SP_CSS_UNICODE_BIDI_NORMAL);
    EXPECT_EQ(item->style->direction.computed, SP_CSS_DIRECTION_RTL);
    auto again = roundtrip(doc.get());
    ASSERT_TRUE(again);
    again->ensureUpToDate();
    auto reopened = again->getObjectsByElement("text");
    ASSERT_EQ(reopened.size(), 2u);
    int ordered = 0;
    for (auto story : reopened) {
        auto text = cast<SPText>(story);
        ASSERT_TRUE(text);
        EXPECT_EQ(sp_te_get_string_multiline(text), letters);
        ordered += direction(text) < 0;
    }
    EXPECT_EQ(ordered, 1);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    EXPECT_GT(direction(item), 0);

    // A centered story with just an insertion point keeps its center.
    desktop.getSelection()->set(other);
    ASSERT_EQ(tool->textItem(), other);
    EXPECT_EQ(rtl->get_tooltip_text().raw(), repair);
    g_signal_emit_by_name(rtl->gobj(), "clicked");
    EXPECT_LT(direction(other), 0);
    EXPECT_EQ(anchor(other), SP_CSS_TEXT_ANCHOR_MIDDLE);
    EXPECT_NEAR(center(other), middle_center, .01);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), original);
    desktop.getSelection()->set(item);

    // A nested run that specifies its own order must retain ordinary direction controls.
    auto span = item->getRepr()->firstChild();
    ASSERT_TRUE(span);
    ASSERT_STREQ(span->name(), "svg:tspan");
    span->setAttribute("unicode-bidi", "normal");
    doc->ensureUpToDate();
    select(4, 0);
    EXPECT_EQ(rtl->get_tooltip_text().raw(), ordinary);
    span->removeAttribute("unicode-bidi");
    doc->ensureUpToDate();
    select(4, 0);
    EXPECT_EQ(rtl->get_tooltip_text().raw(), repair);
    auto source = span->firstChild();
    ASSERT_TRUE(source && source->content());
    source->setContent("\xd7\x90\xd7\x91" "AB");
    doc->ensureUpToDate();
    select(4, 0);
    EXPECT_EQ(rtl->get_tooltip_text().raw(), ordinary);
    desktop.getSelection()->clear();
    wait_for_paint();
    EXPECT_EQ(rtl->get_tooltip_text().raw(), ordinary);
}

// Background panel preparation creates ImageProperties, which subscribes
// to a theme. The isolated fixture does not start the full editor.
struct PropertiesTheme {
    UI::ThemeContext context;
    UI::ThemeContext *previous = INKSCAPE.themecontext;
    PropertiesTheme() { INKSCAPE.themecontext = &context; }
    ~PropertiesTheme() { INKSCAPE.themecontext = previous; }
};

TEST(PropertiesPictures, TransformFieldsKeepBadEditsOffTheCanvas)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    PropertiesTheme theme;
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setInt("/tools/bounding_box", 1);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg width="200" height="120" xmlns="http://www.w3.org/2000/svg"
             xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
          <sodipodi:namedview inkscape:document-units="px"/>
          <rect id="a" x="12" y="15" width="10" height="20"/>
          <rect id="b" x="42" y="15" width="10" height="20"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto selection = desktop.getSelection();
    selection->set(doc->getObjectById("a"));
    selection->add(doc->getObjectById("b"));
    Gtk::Window host;
    ObjectAttributes panel;
    host.set_child(panel);
    host.set_default_size(410, 620);
    panel.setDesktop(&desktop);
    auto close = scope_exit([&] {
        host.unset_focus();
        panel.setDesktop(nullptr);
        host.unset_child();
        host.close();
    });
    host.present();
    wait_for_paint();
    auto edit = [&](char const *id, char const *text) {
        SCOPED_TRACE(id);
        SCOPED_TRACE(text);
        auto spin = dynamic_cast<Widget::InkSpinButton *>(UI::for_each_descendant(panel, [&](Gtk::Widget &w) {
            return !g_strcmp0(gtk_buildable_get_buildable_id(GTK_BUILDABLE(w.gobj())), id)
                ? UI::ForEachResult::_break : UI::ForEachResult::_continue;
        }));
        ASSERT_TRUE(spin);
        Gtk::Entry *entry = nullptr;
        for (auto child = spin->get_first_child(); child; child = child->get_next_sibling()) {
            if ((entry = dynamic_cast<Gtk::Entry *>(child))) break;
        }
        ASSERT_TRUE(entry);
        entry->set_visible(true);
        entry->set_text(text);
        g_signal_emit_by_name(entry->gobj(), "activate");
        doc->ensureUpToDate();
    };
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    doc->setModifiedSinceSave(false);
    for (auto field : {"obj-x", "obj-y", "obj-width", "obj-height", "obj-angle"}) {
        for (auto bad : {"6*", "6/", "8 +", "12%", "1000001"}) {
            edit(field, bad);
            EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
        }
    }
    edit("obj-width", "-10");
    edit("obj-angle", "45pt");
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    auto undo = [&] {
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        wait_for_paint();
        EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    };
    edit("obj-width", "1/2 in + 3pt");
    auto box = selection->geometricBounds();
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->width(), 52., 1e-4);
    EXPECT_NEAR(box->height(), 20., 1e-4);
    undo();
    edit("obj-x", "-1/8 in");
    box = selection->geometricBounds();
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->width(), 40., 1e-4);
    EXPECT_NEAR(box->left(), -12., 1e-4);
    undo();
    edit("obj-angle", "0.25 turn");
    box = selection->geometricBounds();
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->width(), 20., 1e-4);
    EXPECT_NEAR(box->height(), 40., 1e-4);
    undo();
}

TEST(PropertiesPictures, SelectionOpacityAcceptsPercentAndNeverBlanksTheDrawing)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    PropertiesTheme theme;
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg width="200" height="100" xmlns="http://www.w3.org/2000/svg">
          <g id="one" style="opacity:0.1234567;mix-blend-mode:multiply">
            <rect id="child" width="10" height="10" style="fill:#ff0080;opacity:0.6"/>
          </g>
          <rect id="two" x="20" width="15" height="15" style="opacity:0.75;stroke:#336699"/>
          <rect id="three" x="60" width="8" height="9" style="opacity:0.1234567"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto one = cast<SPItem>(doc->getObjectById("one"));
    auto two = cast<SPItem>(doc->getObjectById("two"));
    auto three = cast<SPItem>(doc->getObjectById("three"));
    auto child = cast<SPItem>(doc->getObjectById("child"));
    ASSERT_TRUE(one && two && three && child);
    desktop.getSelection()->set(one);
    desktop.getSelection()->add(two);
    Gtk::Window host;
    ObjectAttributes panel;
    host.set_child(panel);
    host.set_default_size(400, 600);
    panel.setDesktop(&desktop);
    auto close = scope_exit([&] {
        host.unset_focus();
        panel.setDesktop(nullptr);
        host.unset_child();
        host.close();
    });
    host.present();
    wait_for_paint();
    auto opacity = dynamic_cast<Gtk::Entry *>(UI::find_widget_by_name(panel, "PropertiesSelectionOpacity", true));
    ASSERT_TRUE(opacity);
    EXPECT_TRUE(opacity->get_text().empty());
    auto enter = [&](char const *input) {
        opacity->set_text(input);
        g_signal_emit_by_name(opacity->gobj(), "activate");
        doc->ensureUpToDate();
    };
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const child_style = std::string(child->getRepr()->attribute("style"));
    auto const blend = one->style->mix_blend_mode.computed;
    for (auto text : {"", "  ", "6*", "6/", "20 mm", "70% +", "100 + 1", "-5", "nan", "1/0"}) {
        SCOPED_TRACE(text);
        enter(text);
        EXPECT_EQ(opacity->has_css_class("error"), *text && text[0] != ' ');
        EXPECT_EQ(opacity->get_text(), text);
        EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    }
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    for (auto text : {"50", "100 / 2", "25% + 25"}) {
        SCOPED_TRACE(text);
        enter(text);
        EXPECT_FALSE(opacity->has_css_class("error"));
        EXPECT_NEAR(one->style->opacity.as_double(), 0.5, 1e-6);
        EXPECT_NEAR(two->style->opacity.as_double(), 0.5, 1e-6);
        EXPECT_EQ(one->style->mix_blend_mode.computed, blend);
        EXPECT_EQ(child_style, child->getRepr()->attribute("style"));
        EXPECT_NEAR(three->style->opacity.as_double(), 0.1234567, 1e-6);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        wait_for_paint();
        EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    }
    desktop.getSelection()->set(one);
    desktop.getSelection()->add(three);
    wait_for_paint();
    ASSERT_EQ(opacity->get_text(), "12.35");
    g_signal_emit_by_name(opacity->gobj(), "activate");
    doc->ensureUpToDate();
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST(PageToolbarPictures, RejectsPartialEntriesAndReadsTheMarginSpin)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg width="200" height="300" viewBox="0 0 100 100" preserveAspectRatio="none"
             xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
          <sodipodi:namedview inkscape:document-units="px"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    Gtk::Window window;
    Toolbar::PageToolbar toolbar;
    toolbar.setDesktop(&desktop);
    window.set_child(toolbar);
    auto close = scope_exit([&] {
        window.unset_focus();
        toolbar.setDesktop(nullptr);
        window.unset_child();
        window.close();
    });
    window.set_default_size(1300, 96);
    window.present();
    wait_for_paint();
    auto find = [&](char const *name) { return UI::find_widget_by_name(toolbar, name, false); };
    auto size = dynamic_cast<Gtk::Entry *>(find("PageSize"));
    auto margins = dynamic_cast<Gtk::Entry *>(find("PageMargins"));
    auto bleed = dynamic_cast<Gtk::Entry *>(find("PageBleed"));
    auto right = dynamic_cast<UI::Widget::InkSpinButton *>(find("PageMarginRight"));
    ASSERT_TRUE(size && margins && bleed && right);
    auto enter = [](Gtk::Entry &entry, char const *text) {
        entry.set_text(text);
        g_signal_emit_by_name(entry.gobj(), "activate");
    };
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    doc->setModifiedSinceSave(false);
    auto &pages = doc->getPageManager();
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    enter(*size, "200px x 300px / 0");
    EXPECT_TRUE(size->has_css_class("error"));
    EXPECT_EQ(size->get_text(), "200px x 300px / 0");
    enter(*margins, "8px invalid");
    EXPECT_TRUE(margins->has_css_class("error"));
    EXPECT_EQ(margins->get_text(), "8px invalid");
    EXPECT_FALSE(pages.hasPages());
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    enter(*margins, "6px 4px");
    EXPECT_FALSE(margins->has_css_class("error"));
    auto page = pages.getSelected();
    ASSERT_TRUE(page);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), 2);
    g_signal_emit_by_name(margins->gobj(), "icon-press", GTK_ENTRY_ICON_PRIMARY);
    wait_for_paint();
    ASSERT_TRUE(right->get_mapped());
    EXPECT_DOUBLE_EQ(right->get_value(), 4);
    right->set_value(10.);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), 5);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_LEFT), 2);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_TOP), 2);
    auto const after_margin = sp_repr_save_buf(doc->getReprDoc());
    enter(*bleed, "1/0");
    EXPECT_EQ(bleed->get_text(), "1/0");
    EXPECT_TRUE(bleed->has_css_class("error"));
    EXPECT_EQ(after_margin, sp_repr_save_buf(doc->getReprDoc()));
    enter(*bleed, "1/8 in");
    EXPECT_FALSE(bleed->has_css_class("error"));
    EXPECT_EQ(bleed->get_text(), page->getBleedLabel());
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_TOP), 4);
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_LEFT), 6);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(after_margin, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_TOP), 0.);
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_LEFT), 0.);
    EXPECT_EQ(page->getBleed(), page->getRect());
    enter(*size, "(150px + 10px) x 120px * 2");
    doc->ensureUpToDate();
    EXPECT_FALSE(size->has_css_class("error"));
    EXPECT_NEAR(pages.getSelectedPageRect().width(), 160, 1e-5);
    EXPECT_NEAR(pages.getSelectedPageRect().height(), 240, 1e-5);
}

TEST(DocumentTypePictures, ApplyResetSwitch)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    constexpr std::string_view svg = R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" width="300" height="100"
           proof:superscript="0.534567890123 0.234567891234" proof:subscript="0.54321 0.0321"
           proof:small-caps="0.681230000">
        <text id="sample" x="20" y="60" font-size="40">H<tspan style="font-variant-position:super">ABC</tspan></text>
      </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    auto other = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc && other);
    doc->ensureUpToDate();
    other->ensureUpToDate();
    auto const original = TypeSettings::of(doc.get());
    auto const text = cast<SPItem>(doc->getObjectById("sample"));
    ASSERT_TRUE(text);
    auto const initial = text->geometricBounds();
    ASSERT_TRUE(initial);
    SPDesktop desktop(doc->getNamedView());
    SPDesktop second(other->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    Gtk::Window window;
    DocumentProperties dialog;
    dialog.setDesktop(&desktop);
    window.set_child(dialog);
    auto close = scope_exit([&] {
        window.unset_focus();
        dialog.setDesktop(nullptr);
        window.unset_child();
        window.close();
    });
    auto page = UI::find_widget_by_name(dialog, "DocumentTypePage", false);
    ASSERT_TRUE(page);
    auto notebook = GTK_NOTEBOOK(gtk_widget_get_ancestor(GTK_WIDGET(page->gobj()), GTK_TYPE_NOTEBOOK));
    ASSERT_TRUE(notebook);
    auto index = gtk_notebook_page_num(notebook, GTK_WIDGET(page->gobj()));
    ASSERT_GE(index, 0);
    gtk_notebook_set_current_page(notebook, index);
    window.set_default_size(580, 500);
    window.present();
    wait_for_paint();
    auto find = [&](char const *name) { return UI::find_widget_by_name(*page, name, true); };
    auto super = dynamic_cast<Gtk::SpinButton *>(find("TypeSuperscriptSize"));
    auto raise = dynamic_cast<Gtk::SpinButton *>(find("TypeSuperscriptShift"));
    auto sub = dynamic_cast<Gtk::SpinButton *>(find("TypeSubscriptSize"));
    auto lower = dynamic_cast<Gtk::SpinButton *>(find("TypeSubscriptShift"));
    auto caps = dynamic_cast<Gtk::SpinButton *>(find("TypeSmallCapsSize"));
    auto defaults = dynamic_cast<Gtk::Button *>(find("TypeDefaults"));
    auto apply = dynamic_cast<Gtk::Button *>(find("TypeApply"));
    ASSERT_TRUE(super && raise && sub && lower && caps && defaults && apply);
    for (auto spin : {super, raise, sub, lower, caps}) {
        EXPECT_TRUE(spin->get_mapped());
        EXPECT_TRUE(spin->is_sensitive());
        EXPECT_FALSE(spin->list_mnemonic_labels().empty());
    }
    EXPECT_DOUBLE_EQ(super->get_value(), 53.46);
    EXPECT_DOUBLE_EQ(raise->get_value(), 23.46);
    EXPECT_DOUBLE_EQ(sub->get_value(), 54.32);
    EXPECT_DOUBLE_EQ(lower->get_value(), 3.21);
    EXPECT_DOUBLE_EQ(caps->get_value(), 68.12);
    auto click = [](Gtk::Button *button) { g_signal_emit_by_name(button->gobj(), "clicked"); };
    DocumentUndo::setUndoSensitive(doc.get(), true);
    click(apply);
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
    super->set_value(80.25);
    lower->set_value(0);
    dialog.update();
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
    click(apply);
    auto edited = original;
    edited.superscript_size = 0.8025;
    edited.subscript_shift = 0;
    EXPECT_EQ(TypeSettings::of(doc.get()), edited);
    auto root = doc->getReprRoot();
    EXPECT_STREQ(root->attribute("proof:small-caps"), "0.681230000");
    doc->ensureUpToDate();
    auto enlarged = text->geometricBounds();
    ASSERT_TRUE(enlarged);
    EXPECT_GT(enlarged->width(), initial->width() + 1);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
    EXPECT_DOUBLE_EQ(super->get_value(), 53.46);
    EXPECT_DOUBLE_EQ(lower->get_value(), 3.21);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_DOUBLE_EQ(super->get_value(), 80.25);
    click(defaults);
    EXPECT_EQ(TypeSettings::of(doc.get()), edited);
    EXPECT_DOUBLE_EQ(caps->get_value(), 70);
    click(apply);
    EXPECT_EQ(TypeSettings::of(doc.get()), TypeSettings{});
    EXPECT_FALSE(root->attribute("proof:superscript"));
    EXPECT_FALSE(root->attribute("proof:subscript"));
    EXPECT_FALSE(root->attribute("proof:small-caps"));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(TypeSettings::of(doc.get()), edited);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(TypeSettings::of(doc.get()), original);

    // Both documents have the same imported settings. Neither a changed
    // adjustment nor a pending edit in the entry can travel to the second.
    caps->set_value(95);
    super->set_text("90");
    dialog.setDesktop(&second);
    EXPECT_DOUBLE_EQ(caps->get_value(), 68.12);
    click(apply);
    EXPECT_EQ(TypeSettings::of(other.get()), original);
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
}

TEST(DocumentTypePictures, PercentageCalculationsValidateBeforeApply)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" width="300" height="100"
           proof:superscript="0.534567890123 0.234567891234" proof:subscript="0.54321 0.0321"
           proof:small-caps="0.681230000"/>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    Gtk::Window window;
    DocumentProperties dialog;
    dialog.setDesktop(&desktop);
    window.set_child(dialog);
    auto close = scope_exit([&] {
        window.unset_focus();
        dialog.setDesktop(nullptr);
        window.unset_child();
        window.close();
    });
    auto page = UI::find_widget_by_name(dialog, "DocumentTypePage", false);
    ASSERT_TRUE(page);
    auto notebook = GTK_NOTEBOOK(gtk_widget_get_ancestor(GTK_WIDGET(page->gobj()), GTK_TYPE_NOTEBOOK));
    ASSERT_TRUE(notebook);
    auto index = gtk_notebook_page_num(notebook, GTK_WIDGET(page->gobj()));
    ASSERT_GE(index, 0);
    gtk_notebook_set_current_page(notebook, index);
    window.set_default_size(580, 500);
    window.present();
    wait_for_paint();
    auto find = [&](char const *name) { return UI::find_widget_by_name(*page, name, false); };
    auto super = dynamic_cast<Gtk::SpinButton *>(find("TypeSuperscriptSize"));
    auto raise = dynamic_cast<Gtk::SpinButton *>(find("TypeSuperscriptShift"));
    auto sub = dynamic_cast<Gtk::SpinButton *>(find("TypeSubscriptSize"));
    auto lower = dynamic_cast<Gtk::SpinButton *>(find("TypeSubscriptShift"));
    auto caps = dynamic_cast<Gtk::SpinButton *>(find("TypeSmallCapsSize"));
    auto defaults = dynamic_cast<Gtk::Button *>(find("TypeDefaults"));
    auto apply = dynamic_cast<Gtk::Button *>(find("TypeApply"));
    auto error = dynamic_cast<Gtk::Label *>(find("TypePercentageError"));
    ASSERT_TRUE(super && raise && sub && lower && caps && defaults && apply && error);
    for (auto spin : {super, raise, sub, lower, caps}) {
        EXPECT_FALSE(spin->get_numeric());
        EXPECT_GE(spin->get_width_chars(), 9);
        EXPECT_TRUE(gtk_test_accessible_has_relation(GTK_ACCESSIBLE(spin->gobj()),
                                                     GTK_ACCESSIBLE_RELATION_ERROR_MESSAGE));
    }
    auto text = gtk_editable_get_delegate(GTK_EDITABLE(caps->gobj()));
    ASSERT_TRUE(text);
    auto click = [](Gtk::Button *button) { g_signal_emit_by_name(button->gobj(), "clicked"); };
    DocumentUndo::setUndoSensitive(doc.get(), true);
    auto const original = TypeSettings::of(doc.get());
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_TRUE(caps->grab_focus());
    super->set_text("100% / 3");
    sub->set_text("50 + 5");
    lower->set_text("10% - 10");
    for (auto bad : {"50% +", "2 mm", "1 / 0", "0", "400% + 0.001", "70.123%"}) {
        SCOPED_TRACE(bad);
        caps->set_text(bad);
        g_signal_emit_by_name(text, "activate");
        EXPECT_EQ(caps->get_text(), bad);
        EXPECT_DOUBLE_EQ(caps->get_value(), 68.12);
        EXPECT_TRUE(caps->has_css_class("error") && error->get_visible() && !error->get_text().empty());
        ASSERT_TRUE(apply->grab_focus());
        click(apply);
        EXPECT_TRUE(UI::contains_focus(*caps));
        EXPECT_EQ(caps->get_text(), bad);
        EXPECT_EQ(TypeSettings::of(doc.get()), original);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
    }
    caps->set_text("25% * 3");
    g_signal_emit_by_name(text, "activate");
    EXPECT_DOUBLE_EQ(caps->get_value(), 75);
    EXPECT_FALSE(caps->has_css_class("error") || error->get_visible());
    // Apply must also catch pending text that never received Enter or lost focus.
    raise->set_text("1 - 2");
    click(apply);
    EXPECT_TRUE(raise->has_css_class("error") && UI::contains_focus(*raise));
    EXPECT_EQ(raise->get_text(), "1 - 2");
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    raise->set_text("23.46"); // Keep this partner's full imported precision.
    click(apply);
    auto edited = original;
    edited.superscript_size = .3333;
    edited.subscript_size = .55;
    edited.subscript_shift = 0;
    edited.small_caps_size = .75;
    EXPECT_EQ(TypeSettings::of(doc.get()), edited);
    EXPECT_DOUBLE_EQ(super->get_value(), 33.33);
    EXPECT_FALSE(error->get_visible());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    caps->set_text("100 /");
    click(apply);
    ASSERT_TRUE(error->get_visible());
    click(defaults);
    EXPECT_FALSE(caps->has_css_class("error") || error->get_visible());
    EXPECT_DOUBLE_EQ(caps->get_value(), 70);
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
    click(apply);
    EXPECT_EQ(TypeSettings::of(doc.get()), TypeSettings{});
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(TypeSettings::of(doc.get()), original);
}

TEST(PaintTabPictures, OverprintBothThemes)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
        <g id="pair" fill="device-cmyk(0 0 0 1)" stroke="device-cmyk(0 1 0 0)">
          <rect id="on" width="10" height="10" proof:overprint="fill stroke"/>
          <rect width="12" height="12"/>
        </g>
        <rect id="rgb" fill="red" stroke="red" width="10" height="10" proof:overprint="fill stroke"/>
        <rect id="wide" width="30" height="50" transform="scale(5,1)" stroke="black" stroke-width="10mm"/>
        <g id="widths" stroke="black">
          <rect width="30" height="50" stroke-width="2mm"/>
          <rect width="20" height="40" stroke-width="1mm"/>
        </g>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister_desktop = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    auto temp = g_dir_make_tmp("proof-paint-pictures-XXXXXX", nullptr);
    ASSERT_TRUE(temp);
    g_print("Paint pictures in %s\n", temp);
    for (bool dark : {false, true}) PaintTabPictures().capture(temp, dark, desktop);
    g_free(temp);
}

// Check actual text pixels against the background, allowing for antialiasing.
// Using percentiles keeps a single stray pixel from passing a blank readout.
static void check_label_contrast(GdkTexture *texture, graphene_rect_t const &box, bool dark)
{
    auto const width = gdk_texture_get_width(texture);
    auto const height = gdk_texture_get_height(texture);
    ASSERT_GE(box.origin.x, 0);
    ASSERT_GE(box.origin.y, 0);
    ASSERT_LE(box.origin.x + box.size.width, width);
    ASSERT_LE(box.origin.y + box.size.height, height);
    std::vector<guint32> pixels(width * height);
    gdk_texture_download(texture, reinterpret_cast<guchar *>(pixels.data()), width * sizeof(guint32));
    auto linear = [](guint32 channel) {
        auto c = (channel & 255) / 255.;
        return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
    };
    std::vector<double> light;
    for (int y = std::ceil(box.origin.y); y < box.origin.y + box.size.height; ++y) {
        for (int x = std::ceil(box.origin.x); x < box.origin.x + box.size.width; ++x) {
            auto p = pixels[y * width + x]; // cairo ARGB32
            light.push_back(.2126 * linear(p >> 16) + .7152 * linear(p >> 8) + .0722 * linear(p));
        }
    }
    ASSERT_FALSE(light.empty());
    std::sort(light.begin(), light.end());
    EXPECT_EQ(light[light.size() / 2] < .18, dark);
    auto contrast = (light[light.size() * 99 / 100] + .05) / (light[light.size() / 100] + .05);
    EXPECT_GE(contrast, 4.5);
    g_print("Ink inspector %s, %.0fx%.0f, text contrast %.1f:1\n", dark ? "dark" : "light",
            box.size.width, box.size.height, contrast);
}

TEST(InkInspectorPictures, NarrowBothThemes)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    setup_pictures();
    auto icons = IO::Resource::get_path_string(IO::Resource::SYSTEM, IO::Resource::ICONS);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons.c_str());
    auto folder = g_getenv("INKSCAPE_PROFILE_DIR");
    auto temp = folder ? nullptr : g_dir_make_tmp("proof-ink-pictures-XXXXXX", nullptr);
    auto cleanup = scope_exit([&] { g_free(temp); });
    if (!folder) folder = temp;
    ASSERT_TRUE(folder);
    g_print("Ink inspector pictures in %s\n", folder);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><linearGradient id="ramp">
          <stop offset="0" stop-color="#ff9f9f" stop-opacity=".25" proof:ink-tint=".375"
                proof:ink="Copper &amp; &lt;Foil&gt; MetallicOverprintSampleWithAnUnbrokenExtraLongInkName"
                proof:ink-alternate="#ff0000"/>
          <stop id="plain" offset="1" stop-color="#ffffff"/>
        </linearGradient></defs>
        <rect id="ink-panel-owner" width="20" height="10" fill="url(#ramp)"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto ramp = cast<SPGradient>(doc->getObjectById("ramp"));
    auto plain = cast<SPStop>(doc->getObjectById("plain"));
    ASSERT_TRUE(ramp && plain);
    auto spot = ramp->getFirstStop();
    auto ink = Widget::stop_ink(spot);
    ASSERT_TRUE(ink);
    SPDesktop desktop(doc->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister_desktop = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    desktop.getSelection()->set(doc->getObjectById("ink-panel-owner"));
    for (bool dark : {false, true}) {
        SCOPED_TRACE(dark ? "dark" : "light");
        set_picture_theme(dark);
        Gtk::Window window;
        Widget::GradientEditor editor("/gradient-editor", Colors::Space::Type::HSL, true, false);
        Widget::InkInspector *label = nullptr;
        for (auto w = editor.getColorBox().get_first_child(); w; w = w->get_next_sibling()) {
            if (auto child = dynamic_cast<Widget::InkInspector *>(w)) label = child;
        }
        ASSERT_TRUE(label);
        window.set_decorated(false);
        window.set_child(editor);
        auto close = scope_exit([&] { window.unset_child(); window.close(); });
        window.set_default_size(320, 480);
        editor.set_ink_target(&desktop, FOR_FILL);
        editor.setGradient(ramp);
        editor.selectStop(plain);
        window.present();
        wait_for_paint();
        ASSERT_FALSE(label->get_mapped());
        auto button = PaintTabPictures::part<Gtk::Button>(editor, "InkTintButton");
        ASSERT_TRUE(button);
        EXPECT_FALSE(button->get_mapped());
        editor.selectStop(spot);
        wait_for_paint();
        ASSERT_TRUE(label->get_mapped());
        ASSERT_TRUE(button->get_mapped());
        EXPECT_EQ(label->get_text().raw(), Widget::ink_description(*ink).raw());
        EXPECT_NE(label->get_text().raw().find("Copper & <Foil>"), std::string::npos);
        EXPECT_TRUE(label->get_selectable());
        auto layout = gtk_label_get_layout(label->gobj());
        EXPECT_FALSE(pango_layout_is_ellipsized(layout));
        EXPECT_GT(pango_layout_get_line_count(layout), 1);
        int width, height;
        pango_layout_get_pixel_size(layout, &width, &height);
        EXPECT_LE(width, label->get_width() + 1);
        EXPECT_LE(height, label->get_height() + 1);
        EXPECT_LE(label->get_width(), 360);
        auto root = GTK_WIDGET(window.gobj());
        graphene_rect_t box;
        ASSERT_TRUE(gtk_widget_compute_bounds(GTK_WIDGET(label->gobj()), root, &box));
        auto texture = paint_picture(root);
        ASSERT_TRUE(texture);
        auto path = Glib::build_filename(folder, dark ? "ink-inspector-dark.png" : "ink-inspector-light.png");
        EXPECT_TRUE(gdk_texture_save_to_png(texture, path.c_str())) << path;
        check_label_contrast(texture, box, dark);
        g_object_unref(texture);

        PaintTabPictures::click(button);
        auto dialog = PaintTabPictures::tint_dialog();
        ASSERT_TRUE(dialog);
        auto value = PaintTabPictures::part<Gtk::Entry>(*dialog, "InkTintValue");
        ASSERT_TRUE(value && value->get_mapped());
        EXPECT_EQ(value->get_text().raw(), Widget::InkTintDialog::percent_text(37.5));
        auto tint = paint_picture(GTK_WIDGET(dialog->gobj()));
        ASSERT_TRUE(tint);
        auto file = Glib::build_filename(folder, dark ? "ink-tint-dark.png" : "ink-tint-light.png");
        EXPECT_TRUE(gdk_texture_save_to_png(tint, file.c_str())) << file;
        g_object_unref(tint);
        dialog->response(Gtk::ResponseType::CANCEL);
        wait_for_paint();
        EXPECT_FALSE(PaintTabPictures::tint_dialog());
        auto after = Widget::stop_ink(spot);
        ASSERT_TRUE(after);
        EXPECT_EQ(after->tint, ink->tint);
    }
}

} // namespace Inkscape::UI::Dialog
