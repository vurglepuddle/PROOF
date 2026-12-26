// SPDX-License-Identifier: GPL-2.0-or-later
#include "config.h"
#include <algorithm>
#include <cmath>
#include <gtest/gtest.h>
#include "colors/spaces/enum.h"
#include "ui/dialog/export-window/window.h"
#include "ui/dialog/fill-and-stroke.h"
#include "object/sp-gradient.h"
#include "object/sp-item.h"
#include "document.h"
#include "desktop.h"
#include "selection.h"
#include "io/resource.h"
#include "util/scope_exit.h"
#include "extension/init.h"
#include "extension/output.h"
#include "inkscape.h"
#include "ui/widget/gradient-editor.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/ink-inspector.h"
#include <glibmm/convert.h>
#include <glibmm/fileutils.h>
#include <glibmm/main.h>
#include <gtkmm/init.h>
#include <gtkmm/adjustment.h>

namespace Inkscape::UI::Dialog {

static void setup_pictures()
{
    static bool const ready = [] {
        if (!Application::exists()) Application::create(false);
        gtk_init();
        Gtk::init_gtkmm_internals();
        UI::Widget::register_all();
        Extension::init();
        return true;
    }();
    (void)ready;
}

} // namespace Inkscape::UI::Dialog

namespace Inkscape::UI::Dialog::ExportPlanning {

// Only this test opens a window. No input, desktop, format dialogs or file exports.
class WindowPictures {
public:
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
        <rect width="20" height="10" fill="url(#ramp)"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto ramp = cast<SPGradient>(doc->getObjectById("ramp"));
    auto plain = cast<SPStop>(doc->getObjectById("plain"));
    ASSERT_TRUE(ramp && plain);
    auto spot = ramp->getFirstStop();
    auto ink = Widget::stop_ink(spot);
    ASSERT_TRUE(ink);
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
        editor.setGradient(ramp);
        editor.selectStop(plain);
        window.present();
        wait_for_paint();
        ASSERT_FALSE(label->get_mapped());
        editor.selectStop(spot);
        wait_for_paint();
        ASSERT_TRUE(label->get_mapped());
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
    }
}

} // namespace Inkscape::UI::Dialog
