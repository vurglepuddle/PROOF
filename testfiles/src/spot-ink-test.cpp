// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF spot inks: swatch storage, tint display and palette spot flags.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <algorithm>
#include <array>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <glib.h>
#include <glib/gstdio.h>
#include <glibmm/i18n.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/entry.h>
#include <gtkmm/grid.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/scale.h>
#include <gtkmm/window.h>
#include <gtest/gtest.h>

#include "colors/cms/profile.h"
#include "colors/color.h"
#include "colors/document-colors.h"
#include "colors/ink/plate-scene.h"
#include "colors/spaces/cms.h"
#include "colors/ink/ink-source.h"
#include "colors/spaces/base.h"
#include "colors/spaces/enum.h"
#include "desktop.h"
#include "display/drawing-context.h"
#include "display/drawing-surface.h"
#include "display/drawing.h"
#include "display/gray-profile-tiff.h"
#include "display/ink/plate-renderer.h"
#include "display/retained-samples.h"
#include "display/tiff-pixels.h"
#include "doc-per-case-test.h"
#include "document-undo.h"
#include "document.h"
#include "fill-or-stroke.h"
#include "flat-ink-tint.h"
#include "gradient-chemistry.h"
#include "object/gradient-rendering.h"
#include "object/sp-defs.h"
#include "object/sp-gradient.h"
#include "object/sp-item.h"
#include "object/sp-namedview.h"
#include "object/sp-root.h"
#include "object/sp-stop.h"
#include "preferences.h"
#include "selection.h"
#include "spot-ink-name.h"
#include "ui/dialog/ai-palette.h"
#include "ui/dialog/global-palettes.h"
#include "extension/init.h"
#ifdef WITH_CAPYPDF
#include "extension/db.h"
#include "extension/internal/pdfoutput/pdf-output.h"
#include "extension/output.h"
#endif
#include "inkscape.h"
#include "ui/themes.h"
#include "ui/util.h"
#include "ui/widget/generic/spin-button.h"
#include "ui/widget/generic/text-entry.h"
#include "ui/widget/gradient-editor.h"
#include "ui/widget/gradient-with-stops.h"
#include "ui/widget/gtk-registry.h"
#include "ui/widget/image-properties.h"
#include "ui/widget/ink-inspector.h"
#include "ui/widget/ink-property-grid.h"
#include "ui/widget/ink-tint.h"
#include "ui/widget/swatch-editor.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

using namespace Inkscape;
using Colors::Color;
using Colors::Space::Type;
using namespace std::literals;

namespace {

constexpr auto EMPTY_SVG = R"(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100"><defs/></svg>)"sv;

// Big-endian writers for hand-built palette files.
void put16(std::string &out, unsigned value)
{
    out += static_cast<char>((value >> 8) & 0xff);
    out += static_cast<char>(value & 0xff);
}

void put32(std::string &out, uint32_t value)
{
    put16(out, value >> 16);
    put16(out, value & 0xffff);
}

void put_float(std::string &out, float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    put32(out, bits);
}

/// UTF-16BE string with a terminating null, preceded by its length in code units.
void put_utf16(std::string &out, std::string const &text, bool short_length)
{
    auto const units = text.size() + 1;
    short_length ? put16(out, units) : put32(out, units);
    for (unsigned char ch : text) {
        put16(out, ch);
    }
    put16(out, 0);
}

std::string write_temp(std::string const &name, std::string const &bytes)
{
    auto path = std::string(g_get_tmp_dir()) + G_DIR_SEPARATOR_S + name;
    std::ofstream(path, std::ios::binary) << bytes;
    return path;
}

/// Stop colours carry an opacity channel; compare colour channels only.
Color without_opacity(Color color)
{
    color.enableOpacity(false);
    return color;
}

std::string picture_uri(std::string const &bytes, char const *mime)
{
    auto *text = g_base64_encode(reinterpret_cast<guchar const *>(bytes.data()), bytes.size());
    std::string result = std::string("data:") + mime + ";base64," + text;
    g_free(text);
    return result;
}

std::string png_uri(std::string const &bytes)
{
    return picture_uri(bytes, "image/png");
}

class SpotInkTest : public DocPerCaseTest
{
protected:
    void SetUp() override { doc = SPDocument::createNewDocFromMem(EMPTY_SVG); }
    std::unique_ptr<SPDocument> doc;

    SPGradient *ink_swatch(SpotInk::Ink const &ink)
    {
        return cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), ink)));
    }

    XML::Node *picture(SpotInk::Ink const &ink, std::string &png, char const *href = "xlink:href")
    {
        auto const tiff = samples_tiff(3, 1, "\0\x3f\xff"sv, 1, "\xff\x7f\0"sv);
        if (!tiff) return nullptr;
        return picture_from_tiff(ink, png, *tiff, href);
    }

    XML::Node *picture_from_tiff(SpotInk::Ink const &ink, std::string &png, std::string const &tiff,
                                 char const *href = "xlink:href")
    {
        auto const pixels = read_tiff(tiff);
        if (!pixels) return nullptr;
        png = RetainedSamples::ink_png(*pixels, ink, doc.get());
        if (png.empty()) return nullptr;
        auto image = doc->getReprDoc()->createElement("svg:image");
        image->setAttribute(href, png_uri(png));
        RetainedSamples::keep(*image, tiff, png, &ink);
        doc->getReprRoot()->appendChild(image);
        GC::release(image);
        doc->ensureUpToDate();
        return image;
    }
};

} // namespace

namespace {

struct SpotView {
    explicit SpotView(SPDocument &doc) : root(doc.getRoot()), key(SPItem::display_key_new(1))
    {
        drawing.setRoot(root->invoke_show(drawing, key, SP_ITEM_SHOW_DISPLAY));
        drawing.setCacheBudget(2u << 20);
    }
    ~SpotView() { root->invoke_hide(key); }

    static constexpr int width = 160, height = 56;
    using Page = std::array<std::uint32_t, width * height>;

    Page render()
    {
        auto const rect = Geom::IntRect::from_xywh(0, 0, width, height);
        drawing.update();
        Page page{};
        auto surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char *>(page.data()),
                                                           CAIRO_FORMAT_ARGB32, width, height, 4 * width);
        {
            DrawingSurface ds(surface, rect.min());
            DrawingContext dc(ds);
            drawing.render(dc, rect);
        }
        cairo_surface_flush(surface);
        cairo_surface_destroy(surface);
        return page;
    }

    static std::uint32_t sample(Page const &page, int x) { return page[10 * width + x]; }
    Drawing drawing;
    SPRoot *root;
    unsigned key;
};

constexpr auto PREVIEW_DEMO = R"svg(
<svg width="160" height="56" xmlns="http://www.w3.org/2000/svg"
  xmlns:xlink="http://www.w3.org/1999/xlink" xmlns:proof="urn:x-proof:document:1"
  xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" proof:color-mode="CMYK">
  <defs>
    <linearGradient id="full" inkscape:swatch="solid" proof:ink="Violet"
        proof:ink-alternate="lab(55 80 -35)" proof:ink-tint="1">
      <stop stop-color="lab(55 80 -35)"/>
    </linearGradient>
    <linearGradient id="half" inkscape:swatch="solid" proof:ink="Violet"
        proof:ink-alternate="lab(55 80 -35)" proof:ink-tint=".5">
      <stop stop-color="lab(77.5 40 -17.5)"/>
    </linearGradient>
    <mask id="veil" maskUnits="userSpaceOnUse" x="100" y="0" width="20" height="20">
      <rect x="100" width="20" height="20" fill="url(#full)"/>
    </mask>
    <linearGradient id="ordinary">
      <stop offset="0" stop-color="lab(55 80 -35)"/>
      <stop offset="1" stop-color="device-cmyk(0 .7 0 0)"/>
    </linearGradient>
  </defs>
  <rect width="160" height="56" fill="device-cmyk(0 0 0 0)"/>
  <rect id="patch" width="20" height="20" fill="url(#full)"/>
  <rect x="20" width="20" height="20" fill="url(#half)"/>
  <path d="M42 10h16" fill="none" stroke="url(#half)" stroke-width="10"/>
  <rect x="60" width="20" height="20" fill="url(#full)" fill-opacity=".5"/>
  <use x="80" xlink:href="#patch"/>
  <rect x="100" width="20" height="20" fill="device-cmyk(0 0 0 1)" mask="url(#veil)"/>
  <rect x="120" width="20" height="20" fill="device-cmyk(.1 .6 0 .2)"/>
  <rect x="140" width="20" height="20" fill="url(#ordinary)"/>
  <text x="2" y="48" font-size="24" fill="url(#full)">Ink</text>
</svg>)svg"sv;

} // namespace

TEST_F(SpotInkTest, SolidSpotViewsCompareDefinitionAndPressWithoutEditing)
{
    doc = SPDocument::createNewDocFromMem(PREVIEW_DEMO);
    auto other = SPDocument::createNewDocFromMem(PREVIEW_DEMO);
    ASSERT_TRUE(doc && other);
    auto const profile = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(profile);
    ASSERT_TRUE(Colors::DocumentColors::assign(doc.get(), Type::CMYK, profile,
                                               Colors::RenderingIntent::RELATIVE_COLORIMETRIC).empty());
    doc->ensureUpToDate();
    other->ensureUpToDate();
    auto patch = doc->getObjectById("patch")->getRepr();
    patch->setAttribute("data-probe", "ready");
    DocumentUndo::done(doc.get(), RC_("Undo", "Mark a test swatch"), "");
    doc->setModifiedSinceSave(false);
    SpotView first(*doc), second(*doc), unrelated(*other);
    auto const normal = first.render();
    auto const separate = unrelated.render();
    EXPECT_TRUE(second.render() == normal);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const other_before = sp_repr_save_buf(other->getReprDoc());
    auto const plates = Ink::render_plates(Ink::PlateScene::capture(*doc, 1), 96);
    ASSERT_EQ(plates.plates.size(), 5u);
    auto const spot = 4 * SpotView::width * SpotView::height + 10 * SpotView::width;
    ASSERT_GT(plates.data.size(), spot + 30);
    EXPECT_FLOAT_EQ(plates.data[spot + 10], 1);
    EXPECT_FLOAT_EQ(plates.data[spot + 30], .5);

    // Write a synthetic file per mode when a PDF comparison requests it.
    // Use a fresh directory, never an existing file or a desktop dialog.
    auto record = [&](char const *name, SpotView::Page const &page) {
#ifdef WITH_CAPYPDF
        auto const out = g_getenv("PROOF_SPOT_PREVIEW_OUTPUT");
        if (!out || !*out) return;
        if (std::string_view(name) == "normal") {
            ASSERT_EQ(g_mkdir(out, 0700), 0);
        }
        if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
        auto pdf = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
        ASSERT_TRUE(pdf);
        pdf->set_gui(false);
        auto const path = std::string(out) + "/" + name;
        auto copy = page;
        auto const surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char *>(copy.data()),
            CAIRO_FORMAT_ARGB32, SpotView::width, SpotView::height, 4 * SpotView::width);
        auto const result = cairo_surface_write_to_png(surface, (path + ".png").c_str());
        cairo_surface_destroy(surface);
        ASSERT_EQ(result, CAIRO_STATUS_SUCCESS);
        ASSERT_NO_THROW(pdf->save(doc.get(), (path + ".pdf").c_str()));
#endif
    };
    ASSERT_NO_FATAL_FAILURE(record("normal", normal));
    first.drawing.snapshot();
    first.drawing.setSpotPreview(SpotPreview::Definition);
    EXPECT_EQ(first.drawing.spotPreview(*first.drawing.root()), SpotPreview::Definition);
    first.drawing.unsnapshot();
    auto const direct = first.render();
    ASSERT_NO_FATAL_FAILURE(record("definition", direct));
    EXPECT_TRUE(second.render() == normal);
    first.drawing.setSpotPreview(SpotPreview::Process);
    auto const process = first.render();
    ASSERT_NO_FATAL_FAILURE(record("process", process));
    EXPECT_TRUE(second.render() == normal);
    EXPECT_TRUE(unrelated.render() == separate);
    auto const source = Color::parse("lab(55 80 -35)");
    auto const tint = Color::parse("lab(77.5 40 -17.5)");
    auto const press = Colors::DocumentColors::assignedSpace(doc.get());
    ASSERT_TRUE(source && tint && press);
    auto const converted = source->converted(press);
    ASSERT_TRUE(converted);
    Color const half(press, {(*converted)[0] / 2, (*converted)[1] / 2,
                             (*converted)[2] / 2, (*converted)[3] / 2});
    auto check = [&](auto const &page, int x, Color const &expected) {
        auto const target = expected.toRGBA();
        auto const shown = SpotView::sample(page, x);
        for (unsigned shift : {0, 8, 16}) {
            EXPECT_NEAR(int((shown >> shift) & 255), int((target >> (shift + 8)) & 255), 1)
                << "x " << x << ", channel " << shift;
        }
    };
    check(direct, 10, *source);
    check(direct, 30, *tint);
    check(process, 10, *converted);
    check(process, 30, half);
    EXPECT_NE(SpotView::sample(direct, 10), SpotView::sample(process, 10));
    for (auto const &page : {&direct, &process}) {
        EXPECT_EQ(SpotView::sample(*page, 50), SpotView::sample(*page, 30)); // stroke
        EXPECT_EQ(SpotView::sample(*page, 90), SpotView::sample(*page, 10)); // clone
        for (int x : {110, 130, 150}) {
            EXPECT_EQ(SpotView::sample(*page, x), SpotView::sample(normal, x)); // mask, process, gradient
        }
        for (unsigned shift : {0, 8, 16}) {
            auto component = [&](int x) { return (SpotView::sample(*page, x) >> shift) & 255; };
            auto const paper = ((*page)[40 * SpotView::width + 145] >> shift) & 255;
            EXPECT_NEAR(component(70), (component(10) + paper) / 2., 1.5);
        }
    }
    // Text shares the comparison. Ignore exact glyph metrics and hinting.
    auto const text = 24 * SpotView::width;
    EXPECT_FALSE(std::equal(direct.begin() + text, direct.end(), process.begin() + text));
    auto const again = Ink::render_plates(Ink::PlateScene::capture(*doc, 1), 96);
    EXPECT_TRUE(again.plates == plates.plates && again.data == plates.data && again.unknown == plates.unknown);
    first.drawing.setSpotPreview(SpotPreview::Normal);
    EXPECT_TRUE(first.render() == normal);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_EQ(sp_repr_save_buf(other->getReprDoc()), other_before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_FALSE(patch->attribute("data-probe"));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(SpotInkTest, SolidSpotViewsKeepAnRgbDefinitionInACmykDocument)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
<svg width="160" height="56" xmlns="http://www.w3.org/2000/svg"
     xmlns:proof="urn:x-proof:document:1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">
  <defs>
    <linearGradient id="green" inkscape:swatch="solid" proof:ink="Leaf"
        proof:ink-alternate="#00ff00" proof:ink-tint="1">
      <stop stop-color="#00ff00"/>
    </linearGradient>
  </defs>
  <rect width="20" height="20" fill="url(#green)"/>
</svg>)svg"sv);
    ASSERT_TRUE(doc);
    auto const profile = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(profile);
    ASSERT_TRUE(Colors::DocumentColors::assign(doc.get(), Type::CMYK, profile,
                                               Colors::RenderingIntent::RELATIVE_COLORIMETRIC).empty());
    doc->ensureUpToDate();
    SpotView view(*doc);
    view.drawing.setSpotPreview(SpotPreview::Definition);
    EXPECT_EQ(SpotView::sample(view.render(), 10), 0xff00ff00u);
    view.drawing.setSpotPreview(SpotPreview::Process);
    auto const green = SpotView::sample(view.render(), 10);
    EXPECT_NE(green, 0xff00ff00u);

    // A normal swatch edit must refresh both comparisons in an existing view.
    auto const ink = SpotInk::read(doc->getObjectById("green")->getRepr());
    ASSERT_TRUE(ink);
    ASSERT_EQ(SpotInk::redefine(doc.get(), *ink, Color(Type::RGB, {0, 0, 1})), 1);
    doc->ensureUpToDate();
    EXPECT_NE(SpotView::sample(view.render(), 10), green);
    view.drawing.setSpotPreview(SpotPreview::Definition);
    EXPECT_EQ(SpotView::sample(view.render(), 10), 0xff0000ffu);
}

TEST(SpotInkIdTest, ReadableStems)
{
    EXPECT_EQ(SpotInk::id_stem("PANTONE 185 C"), "ink-pantone-185-c");
    EXPECT_EQ(SpotInk::id_stem("CutContour"), "ink-cutcontour");
    EXPECT_EQ(SpotInk::id_stem("  RAL 3020 / Verkehrsrot "), "ink-ral-3020-verkehrsrot");
    EXPECT_EQ(SpotInk::id_stem("***"), "ink-unnamed");
}

TEST(SpotInkIdTest, StemsStayAsciiUnderAWindows1252Locale)
{
    // The editor runs in the user's locale. In a Windows-1252 one, an accented name once gave
    // an id holding a byte no XML reader takes (the Illustrator 7 closeout, 2026-10-21).
    std::string const was = std::setlocale(LC_ALL, nullptr);
    bool const latin = std::setlocale(LC_ALL, ".1252") || std::setlocale(LC_ALL, "en_US.ISO-8859-1");
    EXPECT_EQ(SpotInk::id_stem("Orange sp\xc3\xa9" "cial"), "ink-orange-sp-cial");
    EXPECT_EQ(SpotInk::id_stem("Vert \xc3\x9c"), "ink-vert");
    std::setlocale(LC_ALL, was.c_str());
    if (!latin) GTEST_SKIP() << "no Windows-1252 or Latin-1 locale here; the stems were checked in this one";
}

TEST(SpotInkDisplayTest, CmykTintScalesInk)
{
    auto shown = SpotInk::display_color(Color(Type::CMYK, {0, 0.9, 0.8, 0}), 0.3);
    ASSERT_EQ(shown.getSpace()->getType(), Type::CMYK);
    EXPECT_NEAR(shown[0], 0.0, 1e-9);
    EXPECT_NEAR(shown[1], 0.27, 1e-9);
    EXPECT_NEAR(shown[2], 0.24, 1e-9);
    EXPECT_NEAR(shown[3], 0.0, 1e-9);
}

TEST(SpotInkDisplayTest, LabTintBlendsTowardsPaper)
{
    // PANTONE 2004 CP as Illustrator writes it: L 87.8431, a 0, b 59.
    auto const span = 255.0;
    Color alternate(Type::LAB, {0.878431, (0 + 128) / span, (59 + 128) / span});
    auto shown = SpotInk::display_color(alternate, 0.3);
    ASSERT_EQ(shown.getSpace()->getType(), Type::LAB);
    EXPECT_NEAR(shown[0] * 100, 100 - 0.3 * (100 - 87.8431), 1e-6);
    EXPECT_NEAR(shown[1] * span - 128, 0, 1e-6);
    EXPECT_NEAR(shown[2] * span - 128, 0.3 * 59, 1e-6);
    auto paper = SpotInk::display_color(alternate, 0.0);
    EXPECT_NEAR(paper[0], 1.0, 1e-9);
}

TEST_F(SpotInkTest, EnsureCreatesReusesAndSeparatesTints)
{
    SpotInk::Ink red{"PANTONE 185 C", Color(Type::CMYK, {0, 0.93, 0.79, 0}), 1.0};
    auto const id = SpotInk::ensure(doc.get(), red);
    EXPECT_EQ(id, "ink-pantone-185-c");
    EXPECT_EQ(SpotInk::ensure(doc.get(), red), id) << "same ink and tint must reuse the swatch";

    auto tinted = red;
    tinted.tint = 0.3;
    auto const tint_id = SpotInk::ensure(doc.get(), tinted);
    EXPECT_EQ(tint_id, "ink-pantone-185-c-t30");

    auto grad = cast<SPGradient>(doc->getObjectById(tint_id));
    ASSERT_TRUE(grad);
    EXPECT_TRUE(grad->isSwatch());
    EXPECT_TRUE(grad->isSolid());
    EXPECT_STREQ(grad->getRepr()->attribute("inkscape:label"), "PANTONE 185 C 30%");

    auto ink = SpotInk::read(grad->getRepr());
    ASSERT_TRUE(ink);
    EXPECT_EQ(ink->name, "PANTONE 185 C");
    EXPECT_NEAR(ink->tint, 0.3, 1e-9);
    EXPECT_TRUE(ink->alternate.isClose(red.alternate, 1e-6));
}

TEST_F(SpotInkTest, SameNameDifferentDefinitionGetsItsOwnSwatch)
{
    SpotInk::Ink a{"CutContour", Color(Type::CMYK, {0, 1, 0, 0}), 1.0};
    SpotInk::Ink b{"CutContour", Color(Type::CMYK, {1, 0, 0, 0}), 1.0};
    auto const first = SpotInk::ensure(doc.get(), a);
    auto const second = SpotInk::ensure(doc.get(), b);
    EXPECT_NE(first, second);
    EXPECT_EQ(second, "ink-cutcontour-2");
}

TEST_F(SpotInkTest, InkSurvivesSaveAndReload)
{
    SpotInk::Ink ink{"PANTONE 2004 CP", Color(Type::LAB, {0.878431, 128 / 255.0, 187 / 255.0}), 0.5};
    auto const id = SpotInk::ensure(doc.get(), ink);

    std::string const saved = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_NE(saved.find("xmlns:proof=\"urn:x-proof:document:1\""), std::string::npos) << saved;
    EXPECT_NE(saved.find("proof:ink=\"PANTONE 2004 CP\""), std::string::npos) << saved;

    auto reloaded = SPDocument::createNewDocFromMem(saved);
    ASSERT_TRUE(reloaded);
    auto obj = reloaded->getObjectById(id);
    ASSERT_TRUE(obj);
    auto back = SpotInk::read(obj->getRepr());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->name, ink.name);
    EXPECT_NEAR(back->tint, 0.5, 1e-9);
    EXPECT_EQ(back->alternate.getSpace()->getType(), Type::LAB);
    EXPECT_TRUE(back->alternate.isClose(ink.alternate, 1e-4));
}

TEST(SpotInkEditTest, AlternateForInvertsDisplay)
{
    for (auto alternate : {Color(Type::CMYK, {0, 0.93, 0.79, 0.1}),
                           Color(Type::LAB, {0.878431, 128 / 255.0, 187 / 255.0}),
                           Color(Type::RGB, {0.129, 0.369, 0.561})}) {
        auto shown = SpotInk::display_color(alternate, 0.3);
        auto back = SpotInk::alternate_for(shown, 0.3);
        EXPECT_TRUE(back.isClose(alternate, 1e-6)) << alternate.toString() << " -> " << back.toString();
    }
    auto full = Color(Type::CMYK, {0.2, 0.4, 0.6, 0.8});
    EXPECT_TRUE(SpotInk::alternate_for(full, 1.0).isClose(full, 1e-9));
}

TEST_F(SpotInkTest, EditingATintRedefinesTheWholeInk)
{
    SpotInk::Ink base{"PANTONE 185 C", Color(Type::CMYK, {0, 0.9, 0.8, 0}), 1.0};
    auto tinted = base;
    tinted.tint = 0.3;
    SpotInk::Ink other{"CutContour", Color(Type::CMYK, {0, 1, 0, 0}), 1.0};
    auto base_id = SpotInk::ensure(doc.get(), base);
    auto tint_id = SpotInk::ensure(doc.get(), tinted);
    auto other_id = SpotInk::ensure(doc.get(), other);

    // The user picks a new colour for the 30% swatch, as Fill & Stroke would.
    auto tint_swatch = cast<SPGradient>(doc->getObjectById(tint_id));
    ASSERT_TRUE(tint_swatch);
    sp_change_swatch_color(tint_swatch, Color(Type::CMYK, {0.03, 0.3, 0.15, 0}));

    auto base_ink = SpotInk::read(doc->getObjectById(base_id)->getRepr());
    auto tint_ink = SpotInk::read(doc->getObjectById(tint_id)->getRepr());
    ASSERT_TRUE(base_ink && tint_ink);
    auto expected = Color(Type::CMYK, {0.1, 1.0, 0.5, 0});
    EXPECT_TRUE(base_ink->alternate.isClose(expected, 1e-6)) << base_ink->alternate.toString();
    EXPECT_TRUE(tint_ink->alternate.isClose(expected, 1e-6)) << "tints share the new definition";
    EXPECT_NEAR(tint_ink->tint, 0.3, 1e-9);
    auto tint_stop = cast<SPGradient>(doc->getObjectById(tint_id))->getFirstStop()->getColor();
    EXPECT_TRUE(without_opacity(tint_stop).isClose(SpotInk::display_color(expected, 0.3), 1e-3))
        << tint_stop.toString() << " vs " << SpotInk::display_color(expected, 0.3).toString();

    auto untouched = SpotInk::read(doc->getObjectById(other_id)->getRepr());
    EXPECT_TRUE(untouched->alternate.isClose(other.alternate, 1e-9)) << "other inks are not affected";
}

TEST_F(SpotInkTest, SharedPreviewRefusesEitherInkAndRegistration)
{
    Color const red(Type::RGB, {1, 0, 0}), green(Type::RGB, {0, 1, 0});
    auto const lake = ink_swatch({"Lake", red});
    auto const foil = ink_swatch({"Foil", red});
    ASSERT_TRUE(lake && foil && lake->getFirstStop());
    auto const shared = lake->getFirstStop()->getRepr();
    SpotInk::write(shared, {"Foil", red});
    doc->ensureUpToDate();
    ASSERT_TRUE(SpotInk::read(shared));
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    for (auto swatch : {lake, foil}) {
        auto const ink = SpotInk::read(swatch->getRepr());
        ASSERT_TRUE(ink);
        bool blocked = false;
        EXPECT_FALSE(SpotInk::can_edit_definition(doc.get(), *ink, &blocked)) << ink->name;
        EXPECT_TRUE(blocked);
        sp_change_swatch_color(swatch, green);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    }

    // Matching screen colours don't make a registration stop part of Lake.
    SpotInk::write(shared, {"All", red});
    auto const registered = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_FALSE(SpotInk::can_edit_definition(doc.get(), {"Lake", red}));
    EXPECT_FALSE(SpotInk::can_edit_definition(doc.get(), {"All", red}));
    EXPECT_EQ(SpotInk::redefine(doc.get(), {"Lake", red}, green), 0);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), registered);
}

TEST_F(SpotInkTest, SharedPreviewRequiresOneTintAndCompleteMetadata)
{
    Color const white(Type::RGB, {1, 1, 1}), green(Type::RGB, {0, 1, 0});
    SpotInk::Ink const ink{"Paper", white};
    auto const swatch = ink_swatch(ink);
    ASSERT_TRUE(swatch && swatch->getFirstStop());
    auto const child = swatch->getFirstStop()->getRepr();
    auto refuse = [&] {
        auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
        bool blocked = false;
        EXPECT_FALSE(SpotInk::can_edit_definition(doc.get(), ink, &blocked));
        EXPECT_TRUE(blocked);
        EXPECT_EQ(SpotInk::redefine(doc.get(), ink, green), 0);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    };
    SpotInk::write(child, {"Paper", white, .25}); // Still white on screen.
    refuse();
    child->setAttribute("proof:ink", nullptr);
    refuse();

    // A matching pair is safe to update, including the child's own ink.
    SpotInk::write(child, ink);
    bool blocked = true;
    ASSERT_TRUE(SpotInk::can_edit_definition(doc.get(), ink, &blocked));
    EXPECT_FALSE(blocked);
    EXPECT_EQ(SpotInk::redefine(doc.get(), ink, green), 2);
    for (auto node : {child, swatch->getRepr()}) {
        auto const updated = SpotInk::read(node);
        ASSERT_TRUE(updated);
        EXPECT_EQ(updated->alternate, green);
    }
}

TEST_F(SpotInkTest, EditDefinitionKeepsPrecisePlateChannels)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><proof:inks>
          <proof:ink name="Die" alternate="device-cmyk(.8 .4004 .0000001 .1)" role="Cut"/>
        </proof:inks></defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    Color const old(Type::CMYK, {.8, .4004, .0000001, .1});
    auto full = ink_swatch({"Die", old});
    auto half = ink_swatch({"Die", old, .5});
    ASSERT_TRUE(full && half);
    for (auto swatch : {full, half}) {
        swatch->getRepr()->setAttribute("proof:ink-alternate", "device-cmyk(.8 .4004 .0000001 .1)");
    }
    doc->ensureUpToDate();
    auto const ink = SpotInk::read(half->getRepr());
    ASSERT_TRUE(ink);
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_EQ(SpotInk::edit_definition(doc.get(), *ink, Color(Type::RGB, {1, 0, 0})), 0);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    Color const edited(Type::CMYK, {.35, .4004, .0000001, .1});
    ASSERT_EQ(SpotInk::edit_definition(doc.get(), *ink, edited), 3);
    doc->ensureUpToDate();
    for (auto swatch : {full, half}) {
        auto const updated = SpotInk::read(swatch->getRepr());
        ASSERT_TRUE(updated);
        EXPECT_EQ(updated->alternate.getValues(), edited.getValues());
        auto const tint = swatch == full ? 1. : .5;
        EXPECT_EQ(updated->tint, tint);
        auto const shown = swatch->getFirstStop()->getColor();
        for (unsigned i = 0; i < 4; ++i) EXPECT_EQ(shown[i], edited[i] * tint);
    }
    auto const table = Ink::InkTable::build(*doc);
    auto const id = table->find("Die");
    ASSERT_TRUE(id);
    EXPECT_TRUE(table->conflicts().empty());
    auto const &plate = table->inks()[*id];
    EXPECT_EQ(plate.role, Ink::InkRole::Cut);
    ASSERT_TRUE(plate.canonical && plate.canonical->properties);
    for (unsigned i = 0; i < 4; ++i) EXPECT_EQ(plate.canonical->alternate.solid[i], edited[i]);
}

TEST_F(SpotInkTest, EditDefinitionKeepsRgbAndLabNumbers)
{
    auto check = [&](char const *name, char const *before, char const *after) {
        auto const old = Color::parse(before);
        auto const edited = Color::parse(after);
        ASSERT_TRUE(old && edited);
        auto swatch = ink_swatch({name, *old});
        ASSERT_TRUE(swatch);
        swatch->getRepr()->setAttribute("proof:ink-alternate", before);
        doc->ensureUpToDate();
        auto const ink = SpotInk::read(swatch->getRepr());
        ASSERT_TRUE(ink);
        ASSERT_EQ(SpotInk::edit_definition(doc.get(), *ink, *edited), 1);
        auto const saved = SpotInk::read(swatch->getRepr());
        ASSERT_TRUE(saved);
        EXPECT_EQ(saved->alternate.getSpace(), old->getSpace());
        EXPECT_EQ(saved->alternate.getValues(), edited->getValues());
    };
    check("Ramp", "rgb(17.25 55.125 222.75)", "rgb(88.5 55.125 222.75)");
    check("Paper", "lab(42.15625 10.0625 -7.03125)", "lab(51.03125 10.0625 -7.03125)");
}

TEST_F(SpotInkTest, RecolouringATintUpdatesItsPlateRecordInOneUndoStep)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><proof:inks>
          <proof:ink name="Die" alternate="device-cmyk(0 1 0 0)" role="Cut" laydown="OpaqueIgnore" density=".375"/>
        </proof:inks></defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    Color const magenta(Type::CMYK, {0, 1, 0, 0}), cyan(Type::CMYK, {1, 0, 0, 0});
    auto const full = ink_swatch({"Die", magenta});
    auto const half = ink_swatch({"Die", magenta, .5});
    ASSERT_TRUE(full && half);
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    auto check = [&](Color const &expected) {
        auto const table = Ink::InkTable::build(*doc);
        auto const id = table->find("Die");
        ASSERT_TRUE(id);
        EXPECT_TRUE(table->conflicts().empty());
        auto const &plate = table->inks()[*id];
        EXPECT_EQ(plate.role, Ink::InkRole::Cut);
        EXPECT_EQ(plate.laydown, Ink::InkLaydown::OpaqueIgnore);
        EXPECT_EQ(plate.neutral_density, .375);
        ASSERT_TRUE(plate.canonical && plate.canonical->properties);
        EXPECT_EQ(plate.canonical->alternate.space, Ink::SourceSpace::DeviceCMYK);
        for (unsigned i = 0; i < 4; ++i) EXPECT_EQ(plate.canonical->alternate.solid[i], expected.getValues()[i]);
        for (auto swatch : {full, half}) {
            auto const ink = SpotInk::read(swatch->getRepr());
            ASSERT_TRUE(ink);
            EXPECT_TRUE(ink->alternate.isClose(expected, 1e-6));
            EXPECT_EQ(ink->tint, swatch == full ? 1. : .5);
            EXPECT_EQ(SpotInk::name_use(doc.get(), *ink, "Knife"), SpotInk::NameUse::Free);
        }
    };
    check(magenta);
    sp_change_swatch_color(half, Color(Type::CMYK, {.5, 0, 0, 0}));
    DocumentUndo::done(doc.get(), RC_("Undo", "Change swatch color"), "");
    check(cyan);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(magenta);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(cyan);
}

TEST_F(SpotInkTest, RecolouringRefusesAmbiguousPlateRecordsBeforeEditing)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><proof:inks>
          <proof:ink name="Mismatch" alternate="#0000ff" role="Varnish"/>
          <proof:ink name="Duplicate" alternate="#ff0000" role="Cut"/>
          <proof:ink name="Duplicate" alternate="#ff0000" role="Cut"/>
          <proof:ink name="Split" alternate="#ff0000" role="White"/>
        </proof:inks></defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    Color const red(Type::RGB, {1, 0, 0}), blue(Type::RGB, {0, 0, 1}), green(Type::RGB, {0, 1, 0});
    for (auto name : {"Mismatch", "Duplicate", "Split", "Plain"}) ASSERT_TRUE(ink_swatch({name, red}));
    ASSERT_TRUE(ink_swatch({"Split", blue}));
    ASSERT_TRUE(ink_swatch({"Plain", blue}));
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    for (auto name : {"Mismatch", "Duplicate", "Split"}) {
        SCOPED_TRACE(name);
        EXPECT_EQ(SpotInk::redefine(doc.get(), {name, red}, green), 0);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
    }
    // Without a separate plate record one imported definition can still be repaired.
    EXPECT_EQ(SpotInk::redefine(doc.get(), {"Plain", red}, blue), 1);
    EXPECT_FALSE(SpotInk::conflicts(doc.get(), {"Plain", blue}));
}

TEST_F(SpotInkTest, EditingKeepsTheDefinitionSpace)
{
    SpotInk::Ink pantone{"PANTONE 2004 CP", Color(Type::LAB, {0.878431, 128 / 255.0, 187 / 255.0}), 1.0};
    auto id = SpotInk::ensure(doc.get(), pantone);
    sp_change_swatch_color(cast<SPGradient>(doc->getObjectById(id)), Color(Type::RGB, {0.9, 0.8, 0.3}));
    auto ink = SpotInk::read(doc->getObjectById(id)->getRepr());
    ASSERT_TRUE(ink);
    EXPECT_EQ(ink->alternate.getSpace()->getType(), Type::LAB) << "a Lab ink edited in RGB stays Lab";
}

TEST_F(SpotInkTest, RenamingRenamesTheInkAndKeepsTintLabels)
{
    SpotInk::Ink base{"Spot 1", Color(Type::CMYK, {0, 1, 0, 0}), 1.0};
    auto tinted = base;
    tinted.tint = 0.5;
    auto base_id = SpotInk::ensure(doc.get(), base);
    auto tint_id = SpotInk::ensure(doc.get(), tinted);

    // Renaming from the tint swatch, as typed into the swatch editor's name field.
    sp_rename_swatch(cast<SPGradient>(doc->getObjectById(tint_id)), "CutContour 50%");
    EXPECT_EQ(SpotInk::read(doc->getObjectById(base_id)->getRepr())->name, "CutContour");
    EXPECT_STREQ(doc->getObjectById(base_id)->getRepr()->attribute("inkscape:label"), "CutContour");
    EXPECT_EQ(SpotInk::read(doc->getObjectById(tint_id)->getRepr())->name, "CutContour");
    EXPECT_STREQ(doc->getObjectById(tint_id)->getRepr()->attribute("inkscape:label"), "CutContour 50%");
}

TEST_F(SpotInkTest, TintLabelsKeepFourDecimals)
{
    auto const check = [] {
        EXPECT_EQ(SpotInk::label_for("Lake", 1), "Lake");
        EXPECT_EQ(SpotInk::label_for("Lake", .5), "Lake 50%");
        EXPECT_EQ(SpotInk::label_for("Lake", .07), "Lake 7%");
        EXPECT_EQ(SpotInk::label_for("Lake", .625), "Lake 62.5%");
        EXPECT_EQ(SpotInk::label_for("Lake", .123456), "Lake 12.3456%");
        EXPECT_EQ(SpotInk::label_for("Lake", .000001), "Lake 0.0001%");
        EXPECT_EQ(SpotInk::label_for("Lake", .999999), "Lake 99.9999%");
        EXPECT_EQ(SpotInk::label_for("Lake", 0), "Lake 0%");
        EXPECT_EQ(SpotInk::label_for("Lake", -0.), "Lake 0%");
        EXPECT_EQ(SpotInk::label_for("All", .625), "[Registration] 62.5%");
    };
    check();
    // The label is saved with the document. A decimal comma must not get into it.
    std::string const was = std::setlocale(LC_ALL, nullptr);
    if (std::setlocale(LC_ALL, "de_DE.UTF-8") || std::setlocale(LC_ALL, "German")) check();
    std::setlocale(LC_ALL, was.c_str());

    // Ids and the reuse of swatches are as they were. So is a tint that ensure() stores as full ink.
    SpotInk::Ink ink{"Lake", Color(Type::CMYK, {1, .2, 0, 0}), .99995};
    auto const full = SpotInk::ensure(doc.get(), ink);
    EXPECT_EQ(full, "ink-lake");
    EXPECT_STREQ(doc->getObjectById(full)->getAttribute("inkscape:label"), "Lake");
    EXPECT_FALSE(doc->getObjectById(full)->getAttribute("proof:ink-tint"));
    ink.tint = .625;
    auto const tinted = SpotInk::ensure(doc.get(), ink);
    EXPECT_EQ(tinted, "ink-lake-t63");
    EXPECT_STREQ(doc->getObjectById(tinted)->getAttribute("inkscape:label"), "Lake 62.5%");
    EXPECT_EQ(SpotInk::ensure(doc.get(), ink), tinted);
}

TEST_F(SpotInkTest, RenamingKeepsFractionalTintLabels)
{
    SpotInk::Ink const lake{"Lake", Color(Type::CMYK, {1, .2, 0, 0})};
    auto const id = SpotInk::ensure(doc.get(), lake);
    auto rect = doc->getReprDoc()->createElement("svg:rect");
    rect->setAttribute("id", "item");
    rect->setAttribute("width", "10");
    rect->setAttribute("height", "10");
    rect->setAttribute("style", "fill:url(#" + id + ")");
    doc->getReprRoot()->appendChild(rect);
    GC::release(rect);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item);

    // As Tint… makes them, also closer to paper and to full ink than ensure() tells apart.
    struct Swatch { SPGradient *gradient; std::string suffix; std::string tint; };
    std::vector<Swatch> swatches{{getGradient(item, FOR_FILL), "", ""}};
    ASSERT_TRUE(swatches[0].gradient);
    std::pair<double, char const *> const tints[]{
        {.625, " 62.5%"}, {.000001, " 0.0001%"}, {.999999, " 99.9999%"}, {.3, " 30%"}};
    for (auto const &[tint, suffix] : tints) {
        auto const before = getGradient(item, FOR_FILL);
        auto const ink = FlatInkTint::inspect(item, true, before);
        ASSERT_TRUE(ink);
        ASSERT_EQ(FlatInkTint::apply(item, true, before, *ink, tint), FlatInkTint::Result::Changed);
        doc->ensureUpToDate();
        auto const made = getGradient(item, FOR_FILL);
        ASSERT_TRUE(made && made != before && made->getAttribute("proof:ink-tint"));
        swatches.push_back({made, suffix, made->getAttribute("proof:ink-tint")});
    }
    auto const check = [&](std::string const &name) {
        for (auto const &[gradient, suffix, tint] : swatches) {
            EXPECT_STREQ(gradient->getAttribute("proof:ink"), name.c_str());
            EXPECT_EQ(gradient->getAttribute("inkscape:label"), name + suffix);
            auto const now = gradient->getAttribute("proof:ink-tint");
            EXPECT_EQ(now ? now : "", tint);
        }
    };
    check("Lake");
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();

    // From every swatch, one key after another, as the panel does. The whole ink follows each time.
    for (auto const &[gradient, suffix, tint] : swatches) {
        for (std::string const name : {"M", "Mi", "Mist", "Mist 2"}) {
            sp_rename_swatch(gradient, name + suffix);
            check(name);
        }
    }
    // Nothing but the tint is no name.
    sp_rename_swatch(swatches[1].gradient, " 62.5%");
    check("Mist 2");
    DocumentUndo::done(doc.get(), RC_("Undo", "Rename swatch"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check("Mist 2");
}

TEST_F(SpotInkTest, RenamingKeepsRoundedLabelsAndPercentNames)
{
    SpotInk::Ink ink{"Lake", Color(Type::CMYK, {1, .2, 0, 0})};
    auto const swatch = [&](double tint) {
        ink.tint = tint;
        return cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), ink)));
    };
    auto const full = swatch(1);
    auto const half = swatch(.5);
    auto const exact = swatch(.625);
    auto const rounded = swatch(.375);
    ASSERT_TRUE(full && half && exact && rounded);
    rounded->getRepr()->setAttribute("inkscape:label", "Lake 38%"); // From before labels had decimals.
    std::pair<SPGradient *, char const *> const suffixes[]{
        {full, ""}, {half, " 50%"}, {exact, " 62.5%"}, {rounded, " 38%"}};
    auto const check = [&](std::string const &name) {
        for (auto const &[gradient, suffix] : suffixes) {
            EXPECT_STREQ(gradient->getAttribute("proof:ink"), name.c_str());
            EXPECT_EQ(gradient->getAttribute("inkscape:label"), name + suffix);
        }
    };
    check("Lake");
    for (auto name : {"Lakes", "Lakeside"}) {
        sp_rename_swatch(rounded, std::string(name) + " 38%");
        check(name);
    }
    sp_rename_swatch(rounded, "Mist 37.5%"); // Its tint too, as the panel's description has it.
    check("Mist");

    // Numbers that the swatch's own label doesn't end in belong to the name.
    sp_rename_swatch(half, "PANTONE 185");
    check("PANTONE 185");
    sp_rename_swatch(exact, "Mist 63%");
    check("Mist 63%");
    sp_rename_swatch(exact, "Reef 63% 62.5%");
    check("Reef 63%");
    sp_rename_swatch(full, "Reef 62.5%");
    check("Reef 62.5%");
    sp_rename_swatch(full, "Blue 50%");
    check("Blue 50%");
    sp_rename_swatch(half, "Navy 50% 50%");
    check("Navy 50%");
    sp_rename_swatch(half, "Navy 50%"); // Only its suffix was removed.
    check("Navy 50%");
}

TEST_F(SpotInkTest, TypingThroughAnotherInksNameLeavesThatInkAlone)
{
    SpotInk::Ink const blue{"Blue", Color(Type::CMYK, {1, .5, 0, 0})};
    SpotInk::Ink const half{blue.name, blue.alternate, .5};
    // With the same definition the other ink once followed every further key. With one of its own it didn't,
    // but the plate had two definitions for as long as the names were the same.
    for (auto const &alternate : {blue.alternate, Color(Type::CMYK, {0, 1, 1, 0})}) {
        SCOPED_TRACE(alternate.toString());
        doc = SPDocument::createNewDocFromMem(EMPTY_SVG);
        SpotInk::Ink const red{"Red", alternate};
        auto const full = ink_swatch(blue);
        auto const tint = ink_swatch(half);
        auto const other = ink_swatch(red);
        ASSERT_TRUE(full && tint && other);
        auto gradient = doc->getReprDoc()->createElement("svg:linearGradient");
        auto stop = doc->getReprDoc()->createElement("svg:stop");
        gradient->appendChild(stop);
        doc->getDefs()->getRepr()->appendChild(gradient);
        SpotInk::write(stop, red);
        DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
        DocumentUndo::clearUndo(doc.get());
        auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();

        std::string typed, name = "Blue";
        for (char key : "Red Foil"s) {
            typed += key;
            SCOPED_TRACE(typed);
            sp_rename_swatch(tint, typed + " 50%");
            if (typed != "Red") name = typed; // At the other ink's name it keeps "Re".
            EXPECT_STREQ(full->getAttribute("proof:ink"), name.c_str());
            EXPECT_STREQ(tint->getAttribute("proof:ink"), name.c_str());
            EXPECT_EQ(full->getAttribute("inkscape:label"), name);
            EXPECT_EQ(tint->getAttribute("inkscape:label"), name + " 50%");
            EXPECT_STREQ(other->getAttribute("proof:ink"), "Red");
            EXPECT_STREQ(other->getAttribute("inkscape:label"), "Red");
            EXPECT_STREQ(stop->attribute("proof:ink"), "Red");
        }
        EXPECT_EQ(name, "Red Foil");
        DocumentUndo::done(doc.get(), RC_("Undo", "Rename swatch"), "");
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
        GC::release(stop);
        GC::release(gradient);
    }
}

TEST_F(SpotInkTest, RenamingRefusesOnlyExactReservedAndBlankNames)
{
    using Use = SpotInk::NameUse;
    SpotInk::Ink ink{"Blue", Color(Type::CMYK, {1, .5, 0, 0})};
    auto const swatch = ink_swatch(ink);
    ASSERT_TRUE(swatch && ink_swatch({"Foil", Color(Type::CMYK, {0, 0, 0, .5})}));
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    std::pair<char const *, Use> const refused[]{
        {"", Use::Blank},
        {"  ", Use::Blank},
        {"\t\n", Use::Blank},
        {"\xc2\xa0\xe2\x80\x83", Use::Blank}, // No-break and em space.
        {"\xe2\x80\x8b", Use::Blank},         // Zero-width space.
        {"All", Use::EveryPlate},
        {"[Registration]", Use::EveryPlate},
        {"None", Use::NoPlate},
        {"Cyan", Use::Process},
        {"Magenta", Use::Process},
        {"Yellow", Use::Process},
        {"Black", Use::Process},
        {"Foil", Use::Conflict},
    };
    for (auto const &[name, use] : refused) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(SpotInk::name_use(doc.get(), ink, name) == use);
        EXPECT_EQ(SpotInk::rename(doc.get(), ink, name), 0);
        sp_rename_swatch(swatch, name);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    }
    // Plates are told apart by their exact names, and most of these are only passed through.
    for (std::string const name : {"all", "ALL", " All", "All ", "none", "black", "Black ", "Blackcurrant",
                                   "Process Black", "Registration", "foil", "Foil ", " Foil", "Foil 50%",
                                   "\xc3\x89" "clat", "E\xcc\x81" "clat", "\xc2\xa0x"}) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(SpotInk::name_use(doc.get(), ink, name) == Use::Free);
        EXPECT_EQ(SpotInk::rename(doc.get(), ink, name), 1);
        EXPECT_STREQ(swatch->getAttribute("proof:ink"), name.c_str());
        ink.name = name;
    }
}

TEST_F(SpotInkTest, NameGuardRejectsInvalidBytesBeforeWriting)
{
    SpotInk::Ink const blue{"Blue", Color(Type::CMYK, {1, .5, 0, 0})};
    ASSERT_TRUE(ink_swatch(blue));
    auto process = sp_document_default_gradient_vector(doc.get(), blue.alternate, 1, true);
    ASSERT_TRUE(process);
    process->setSwatch();
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    for (auto const &name : {"A\0B"s, "A\tB"s, "A\nB"s, "A\x7f"s, "A\xc3"s, "A\xff"s}) {
        SCOPED_TRACE(name);
        EXPECT_FALSE(Ink::Detail::valid_ink_name(name));
        EXPECT_EQ(SpotInk::name_use(doc.get(), blue, name), SpotInk::NameUse::Invalid);
        EXPECT_EQ(SpotInk::rename(doc.get(), blue, name), 0);
        EXPECT_FALSE(SpotInk::make_spot(doc.get(), process->getRepr(), name));
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
}

TEST_F(SpotInkTest, NameGuardChecksAllDefinitionsBeforeCombining)
{
    // Each of A's two definitions agrees with the selected swatch. Only
    // the lower one conflicts with C, so comparing one pair would fail.
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs>
          <linearGradient proof:ink="A" proof:ink-alternate="device-cmyk(.5 0 0 0)"/>
          <linearGradient proof:ink="A" proof:ink-alternate="device-cmyk(.49993 0 0 0)" proof:ink-tint=".4"/>
          <linearGradient proof:ink="B" proof:ink-alternate="device-cmyk(.5005 0 0 0)"/>
          <linearGradient proof:ink="C" proof:ink-alternate="device-cmyk(.50007 0 0 0)"/>
          <linearGradient proof:ink="D" proof:ink-alternate="device-cmyk(.50002 0 0 0)"/>
        </defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    SpotInk::Ink const a{"A", Color(Type::CMYK, {.5, 0, 0, 0})};
    ASSERT_TRUE(Ink::InkTable::build(*doc)->conflicts().empty());
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    for (auto name : {"B", "C"}) {
        EXPECT_EQ(SpotInk::name_use(doc.get(), a, name), SpotInk::NameUse::Conflict);
        EXPECT_EQ(SpotInk::join(doc.get(), a, name), 0);
        EXPECT_EQ(SpotInk::rename(doc.get(), a, name), 0);
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
    EXPECT_EQ(SpotInk::name_use(doc.get(), a, "D"), SpotInk::NameUse::Same);
    EXPECT_EQ(SpotInk::join(doc.get(), a, "D"), 2);
    EXPECT_TRUE(Ink::InkTable::build(*doc)->conflicts().empty());
}

TEST_F(SpotInkTest, NameGuardRefusesToCombineOnlyPartOfTheSourcePlate)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
           xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">
        <defs>
          <linearGradient id="tint" inkscape:swatch="solid" proof:ink="Old"
              proof:ink-alternate="device-cmyk(0 1 0 0)" proof:ink-tint=".375">
            <stop stop-color="device-cmyk(0 .375 0 0)"/>
          </linearGradient>
          <linearGradient id="ramp">
            <stop id="half" proof:ink="Old" proof:ink-alternate="device-cmyk(0 1 0 0)"
                  proof:ink-tint=".5" stop-color="device-cmyk(0 .5 0 0)"/>
            <stop offset="1" stop-color="white"/>
          </linearGradient>
        </defs>
        <rect id="art" width="10" height="10" fill="url(#tint)" stroke="url(#ramp)"
              proof:overprint="fill stroke" proof:overprint-mode="1"/>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    SpotInk::Ink const old{"Old", Color(Type::CMYK, {0, 1, 0, 0}), .375};
    SpotInk::Ink const kept{"Kept", old.alternate};
    ASSERT_TRUE(ink_swatch(kept));
    std::string png;
    auto image = picture({old.name, old.alternate, .625}, png);
    ASSERT_TRUE(image);
    EXPECT_EQ(SpotInk::name_use(doc.get(), old, kept.name), SpotInk::NameUse::Same);

    // A conflicting swatch has appeared since the editor offered to combine.
    SpotInk::Ink const other{"Old", Color(Type::CMYK, {1, 0, 0, 0})};
    ASSERT_TRUE(ink_swatch(other));
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_EQ(SpotInk::name_use(doc.get(), old, kept.name), SpotInk::NameUse::Conflict);
    EXPECT_EQ(SpotInk::join(doc.get(), old, kept.name), 0);
    EXPECT_EQ(SpotInk::join(doc.get(), kept, old.name), 0);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);

    ASSERT_EQ(SpotInk::rename(doc.get(), other, "Separate"), 1);
    EXPECT_EQ(SpotInk::rename(doc.get(), old, kept.name), 0);
    ASSERT_EQ(SpotInk::join(doc.get(), old, kept.name), 3);
    auto const tint = doc->getObjectById("tint");
    auto const half = doc->getObjectById("half");
    auto const art = doc->getObjectById("art");
    ASSERT_TRUE(tint && half && art);
    EXPECT_STREQ(tint->getAttribute("inkscape:label"), "Kept 37.5%");
    EXPECT_STREQ(tint->getAttribute("proof:ink-tint"), ".375");
    EXPECT_STREQ(half->getAttribute("proof:ink"), "Kept");
    EXPECT_STREQ(half->getAttribute("proof:ink-tint"), ".5");
    EXPECT_STREQ(art->getAttribute("proof:overprint"), "fill stroke");
    EXPECT_STREQ(art->getAttribute("proof:overprint-mode"), "1");
    auto const samples = RetainedSamples::read(*image, png, 3, 1);
    ASSERT_EQ(samples.state, RetainedSamples::State::Valid);
    ASSERT_TRUE(samples.ink);
    EXPECT_EQ(samples.ink->name, kept.name);
    EXPECT_EQ(samples.ink->tint, .625);
}

TEST_F(SpotInkTest, NameGuardKeepsSeparateColourModelsAndExistingTints)
{
    auto const named = Color::parse("red");
    ASSERT_TRUE(named);
    SpotInk::Ink const numbered{"Numbers", Color(Type::RGB, {1, 0, 0}), .5};
    auto const half = ink_swatch(numbered);
    ASSERT_TRUE(half && ink_swatch({"Keyword", *named}));
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_EQ(SpotInk::name_use(doc.get(), numbered, "Keyword"), SpotInk::NameUse::Conflict);
    EXPECT_EQ(SpotInk::join(doc.get(), numbered, "Keyword"), 0);
    EXPECT_FALSE(SpotInk::make_spot(doc.get(), half->getRepr(), numbered.name));
    EXPECT_FALSE(SpotInk::make_spot(doc.get(), half->getRepr(), "Other"));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
}

TEST_F(SpotInkTest, NameGuardMovesThePlateRecordAndUndoesItWithTheInk)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><proof:inks>
          <proof:ink name="Die" alternate="device-cmyk(0 1 0 0)" role="Cut" laydown="OpaqueIgnore" density=".375"/>
        </proof:inks></defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    SpotInk::Ink const die{"Die", Color(Type::CMYK, {0, 1, 0, 0})};
    auto const full = ink_swatch(die);
    auto const half = ink_swatch({die.name, die.alternate, .5});
    ASSERT_TRUE(full && half);
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    auto check = [&](char const *name, char const *absent) {
        auto const table = Ink::InkTable::build(*doc);
        auto const id = table->find(name);
        ASSERT_TRUE(id);
        EXPECT_FALSE(table->find(absent));
        EXPECT_TRUE(table->conflicts().empty());
        auto const &plate = table->inks()[*id];
        EXPECT_EQ(plate.role, Ink::InkRole::Cut);
        EXPECT_EQ(plate.laydown, Ink::InkLaydown::OpaqueIgnore);
        EXPECT_EQ(plate.neutral_density, .375);
        EXPECT_STREQ(full->getAttribute("proof:ink"), name);
        EXPECT_STREQ(half->getAttribute("proof:ink"), name);
    };
    sp_rename_swatch(half, "Knife 50%");
    DocumentUndo::done(doc.get(), RC_("Undo", "Rename swatch"), "");
    check("Knife", "Die");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check("Die", "Knife");
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check("Knife", "Die");
}

TEST_F(SpotInkTest, NameGuardRefusesToCombineOrSplitPlateRecords)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><proof:inks>
          <proof:ink name="Declared" alternate="#ff0000" role="White"/>
          <proof:ink name="Cut" alternate="#ff0000" role="Cut"/>
          <proof:ink name="Split" alternate="#ff0000" role="Cut"/>
          <proof:ink name="Twin" alternate="#ff0000" role="Cut"/>
          <proof:ink name="Twin" alternate="#ff0000" role="White"/>
          <proof:ink name="Mismatch" alternate="#0000ff" role="Varnish"/>
        </proof:inks></defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    Color const red(Type::RGB, {1, 0, 0});
    for (auto name : {"Plain", "Cut", "Split", "Twin", "Mismatch"}) ASSERT_TRUE(ink_swatch({name, red}));
    ASSERT_TRUE(ink_swatch({"Split", Color(Type::RGB, {0, 1, 0})}));
    auto process = sp_document_default_gradient_vector(doc.get(), red, 1, true);
    ASSERT_TRUE(process);
    process->setSwatch();
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();
    auto refuse = [&](SpotInk::Ink const &ink, std::string const &name) {
        EXPECT_EQ(SpotInk::name_use(doc.get(), ink, name), SpotInk::NameUse::PlateRecord);
        EXPECT_EQ(SpotInk::rename(doc.get(), ink, name), 0);
        EXPECT_EQ(SpotInk::join(doc.get(), ink, name), 0);
    };
    refuse({"Plain", red}, "Declared");
    refuse({"Cut", red}, "Plain");
    for (auto name : {"Split", "Twin", "Mismatch"}) refuse({name, red}, "New");
    EXPECT_FALSE(SpotInk::make_spot(doc.get(), process->getRepr(), "Declared"));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
}

TEST_F(SpotInkTest, RegistrationKeepsItsNameAndImportedNamesCanBeRepaired)
{
    using Use = SpotInk::NameUse;
    Color const key(Type::CMYK, {0, 0, 0, 1});
    SpotInk::Ink const all{"All", Color(Type::CMYK, {1, 1, 1, 1})};
    SpotInk::Ink const half{all.name, all.alternate, .5};
    auto const registration = ink_swatch(all);
    auto const tint = ink_swatch(half);
    ASSERT_TRUE(registration && tint);
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    // Its own label is no new name. One key more or less in that would take the marks off every other plate.
    for (auto label : {"[Registration]", "[Registration]x", "[Registration", "All", "Marks"}) {
        SCOPED_TRACE(label);
        sp_rename_swatch(registration, label);
        sp_rename_swatch(tint, std::string(label) + " 50%");
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    }
    EXPECT_EQ(SpotInk::name_from_label(registration->getRepr(), "[Registration]"), "All");
    EXPECT_EQ(SpotInk::name_from_label(tint->getRepr(), "[Registration] 50%"), "All");
    EXPECT_TRUE(SpotInk::name_use(doc.get(), all, "All") == Use::Free);
    EXPECT_TRUE(SpotInk::name_use(doc.get(), all, "Marks") == Use::Fixed);

    // A file can hold names that can't be typed here. They stay until they are changed, and can be.
    int count = 0;
    for (auto broken : {"None", "Black", " ", "[Registration]"}) {
        SCOPED_TRACE(broken);
        auto const swatch = ink_swatch({broken, key});
        ASSERT_TRUE(swatch);
        EXPECT_TRUE(SpotInk::name_use(doc.get(), {broken, key}, broken) == Use::Free);
        EXPECT_STREQ(swatch->getAttribute("proof:ink"), broken);
        auto const repaired = "Repaired " + std::to_string(++count);
        sp_rename_swatch(swatch, repaired);
        EXPECT_STREQ(swatch->getAttribute("proof:ink"), repaired.c_str());
    }
    // So can one of two definitions under a single name. Back again is a new conflict.
    auto const first = ink_swatch({"Twin", key});
    auto const second = ink_swatch({"Twin", all.alternate});
    ASSERT_TRUE(first && second && first != second);
    sp_rename_swatch(second, "Twin 2");
    EXPECT_STREQ(first->getAttribute("proof:ink"), "Twin");
    EXPECT_STREQ(second->getAttribute("proof:ink"), "Twin 2");
    sp_rename_swatch(second, "Twin");
    EXPECT_STREQ(second->getAttribute("proof:ink"), "Twin 2");
}

TEST_F(SpotInkTest, InksOfOneDefinitionCombineOnlyOnPurpose)
{
    using Use = SpotInk::NameUse;
    Color const red(Type::CMYK, {0, .93, .79, 0});
    SpotInk::Ink const old{"PANTONE 185 CV", red};
    SpotInk::Ink const half{old.name, red, .5};
    SpotInk::Ink const now{"PANTONE 185 C", red};
    auto const full = ink_swatch(old);
    auto const tint = ink_swatch(half);
    auto const kept = ink_swatch(now);
    ASSERT_TRUE(full && tint && kept && ink_swatch({"CutContour", Color(Type::CMYK, {1, 0, 0, 0})}));
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc()).raw();

    EXPECT_TRUE(SpotInk::name_use(doc.get(), old, now.name) == Use::Same);
    EXPECT_EQ(SpotInk::rename(doc.get(), old, now.name), 0);
    for (auto name : {"CutContour", "New", "Black", "", "PANTONE 185 CV"}) {
        EXPECT_EQ(SpotInk::join(doc.get(), old, name), 0) << name;
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);

    EXPECT_EQ(SpotInk::join(doc.get(), old, now.name), 2);
    for (auto swatch : {full, tint, kept}) EXPECT_STREQ(swatch->getAttribute("proof:ink"), "PANTONE 185 C");
    EXPECT_STREQ(full->getAttribute("inkscape:label"), "PANTONE 185 C");
    EXPECT_STREQ(tint->getAttribute("inkscape:label"), "PANTONE 185 C 50%");
    DocumentUndo::done(doc.get(), RC_("Undo", "Combine spot inks"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), original);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(SpotInkTest, MakingASpotNeedsANameWithoutAnotherPlate)
{
    Color const grey(Type::CMYK, {0, 0, 0, .2});
    auto const swatch = sp_document_default_gradient_vector(doc.get(), grey, 1, true);
    ASSERT_TRUE(swatch);
    swatch->setSwatch();
    ASSERT_TRUE(ink_swatch({"Foil", Color(Type::CMYK, {0, 0, 0, .5})}));
    auto const varnish = ink_swatch({"Varnish", grey});
    ASSERT_TRUE(varnish);
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    for (auto name : {"", " ", "All", "[Registration]", "None", "Cyan", "Magenta", "Yellow", "Black", "Foil"}) {
        SCOPED_TRACE(name);
        EXPECT_FALSE(SpotInk::make_spot(doc.get(), swatch->getRepr(), name));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    }
    ASSERT_TRUE(SpotInk::make_spot(doc.get(), swatch->getRepr(), "foil"));
    SpotInk::make_process(swatch->getRepr());

    // Another swatch of an ink with this very definition. The ink's own swatch stays as it was.
    std::string const label = varnish->getAttribute("inkscape:label");
    std::string const alternate = varnish->getAttribute("proof:ink-alternate");
    ASSERT_TRUE(SpotInk::make_spot(doc.get(), swatch->getRepr(), "Varnish"));
    EXPECT_STREQ(swatch->getAttribute("proof:ink"), "Varnish");
    EXPECT_EQ(varnish->getAttribute("inkscape:label"), label);
    EXPECT_EQ(varnish->getAttribute("proof:ink-alternate"), alternate);

    // An unreadable definition is no ink to run into. Turning the switch on repairs the swatch.
    swatch->setAttribute("proof:ink", "Lost");
    swatch->setAttribute("proof:ink-alternate", "not-a-colour");
    ASSERT_FALSE(SpotInk::read(swatch->getRepr()));
    ASSERT_TRUE(SpotInk::make_spot(doc.get(), swatch->getRepr(), "Lost"));
    auto const ink = SpotInk::read(swatch->getRepr());
    ASSERT_TRUE(ink);
    EXPECT_EQ(ink->name, "Lost");
    EXPECT_TRUE(ink->alternate.isClose(grey, 1e-6));
}

TEST_F(SpotInkTest, StopsAndPicturesFollowTheirInk)
{
    // A gradient from the ink to paper and a picture of three pixels in it: full ink, half, none.
    SpotInk::Ink const red{"PROOF Red", Color(Type::CMYK, {0, 1, 0.8, 0}), 1.0};
    auto const id = SpotInk::ensure(doc.get(), red);
    auto xml = doc->getReprDoc();
    auto gradient = xml->createElement("svg:linearGradient");
    auto stop = xml->createElement("svg:stop");
    gradient->appendChild(stop);
    doc->getDefs()->getRepr()->appendChild(gradient);
    SpotInk::write(stop, {red.name, red.alternate, 0.5});
    auto image = xml->createElement("svg:image");
    doc->getReprRoot()->appendChild(image);
    std::string const samples("\0\x80\xff", 3);
    auto const tiff = samples_tiff(3, 1, samples, 1);
    ASSERT_TRUE(tiff);
    auto const pixels = read_tiff(*tiff);
    ASSERT_TRUE(pixels);
    auto const png = RetainedSamples::ink_png(*pixels, red, doc.get());
    ASSERT_FALSE(png.empty());
    image->setAttribute("xlink:href", png_uri(png));
    RetainedSamples::keep(*image, *tiff, png, &red);
    std::string const kept = image->attribute("proof:samples");
    EXPECT_EQ(RetainedSamples::read(*image, png, 3, 1).state, RetainedSamples::State::Valid);

    auto swatch = cast<SPGradient>(doc->getObjectById(id));
    sp_rename_swatch(swatch, "PROOF Blue");
    EXPECT_STREQ(stop->attribute("proof:ink"), "PROOF Blue");
    EXPECT_STREQ(image->attribute("proof:ink"), "PROOF Blue");
    EXPECT_FALSE(image->attribute("inkscape:label"));

    Color const blue(Type::CMYK, {1, 0.4, 0, 0});
    sp_change_swatch_color(swatch, blue);
    auto const now = SpotInk::read(image);
    ASSERT_TRUE(now && SpotInk::read(stop));
    EXPECT_TRUE(now->alternate.isClose(blue, 1e-6));
    EXPECT_TRUE(SpotInk::read(stop)->alternate.isClose(blue, 1e-6));
    EXPECT_NEAR(SpotInk::read(stop)->tint, 0.5, 1e-9);
    EXPECT_NE(std::string(stop->attribute("style")).find("device-cmyk(0.5 0.2 0 0)"), std::string::npos)
        << stop->attribute("style");
    // The picture's own amounts stay; the RGB it is shown with is the new ink's, and is known as its own.
    EXPECT_EQ(image->attribute("proof:samples"), kept);
    auto const again = RetainedSamples::ink_png(*pixels, *now, doc.get());
    EXPECT_NE(again, png);
    EXPECT_EQ(image->attribute("xlink:href"), png_uri(again));
    EXPECT_EQ(RetainedSamples::read(*image, again, 3, 1).state, RetainedSamples::State::Valid);
    // A picture put in its place isn't in the ink any more.
    EXPECT_EQ(RetainedSamples::read(*image, png, 3, 1).state, RetainedSamples::State::Stale);
    // The colours of a swatch of each tint.
    auto const shown = RetainedSamples::ink_colours(*now, doc.get());
    EXPECT_EQ(shown[255], (std::array<std::uint8_t, 3>{255, 255, 255}));
    EXPECT_GT(shown[0][2], shown[0][0]);
    // As a version of PROOF that knows no ink reads it: not its picture, so not printed black.
    image->removeAttribute("proof:ink");
    EXPECT_EQ(RetainedSamples::read(*image, again, 3, 1).state, RetainedSamples::State::Stale);
    GC::release(stop);
    GC::release(gradient);
    GC::release(image);
}

TEST_F(SpotInkTest, InspectorOnlyNamesThePicturesOwnInk)
{
    using namespace UI::Widget;
    SpotInk::Ink const ink{"Blue & <Foil> 50%", Color(Type::CMYK, {1, 0, 0, 0}), .375};
    std::string png;
    auto node = picture(ink, png);
    ASSERT_TRUE(node);
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const shown = picture_ink(image);
    ASSERT_TRUE(shown);
    EXPECT_EQ(shown->name, ink.name);
    EXPECT_DOUBLE_EQ(shown->tint, ink.tint);
    auto const text = ink_description(*shown).raw();
    EXPECT_NE(text.find(ink.name), std::string::npos);
    EXPECT_NE(text.find(Glib::ustring::format(37.5, "%").raw()), std::string::npos);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(picture_ink(nullptr));
    node->setAttribute("proof:samples-for", "stale");
    EXPECT_FALSE(picture_ink(image));
    node->setAttribute("proof:samples-for", RetainedSamples::binding(png, true));
    ASSERT_EQ(SpotInk::make_process(doc.get(), ink), 1);
    doc->ensureUpToDate();
    EXPECT_FALSE(picture_ink(image));
}

TEST_F(SpotInkTest, InspectorUsesValidatedPictureUntilSamplesChange)
{
    using UI::Widget::picture_ink;
    SpotInk::Ink const ink{"Violet", Color(Type::CMYK, {.5, 1, 0, 0}), .5};
    std::string png;
    auto node = picture(ink, png);
    ASSERT_TRUE(node);
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    ASSERT_TRUE(image->hasVerifiedInk());
    auto const display = image->pixbuf;
    node->setAttribute("x", "25");
    doc->ensureUpToDate();
    EXPECT_EQ(image->pixbuf, display);
    EXPECT_TRUE(image->hasVerifiedInk());
    ASSERT_TRUE(picture_ink(image));
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");

    // A raw XML edit bypasses setHrefAttribute. Until the next update the
    // previous pixbuf still matches the old samples, but no longer the href.
    auto const other = samples_tiff(3, 1, "\xff\x3f\0"sv, 1);
    ASSERT_TRUE(other);
    auto const pixels = read_tiff(*other);
    ASSERT_TRUE(pixels);
    auto const changed = RetainedSamples::ink_png(*pixels, ink, doc.get());
    ASSERT_FALSE(changed.empty());
    node->setAttribute("xlink:href", png_uri(changed));
    EXPECT_FALSE(picture_ink(image));
    doc->ensureUpToDate();
    EXPECT_FALSE(picture_ink(image));
    DocumentUndo::done(doc.get(), RC_("Undo", "Replace picture"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    ASSERT_TRUE(picture_ink(image));

    // A different, well-formed TIFF with the wrong dimensions must not be
    // trusted merely because the PNG and its binding are still identical.
    auto smaller = samples_tiff(2, 1, "\0\xff"sv, 1);
    ASSERT_TRUE(smaller);
    node->setAttribute("proof:samples", picture_uri(*smaller, "image/tiff"));
    EXPECT_FALSE(image->hasVerifiedInk());
    EXPECT_FALSE(picture_ink(image));
    doc->ensureUpToDate();
    EXPECT_FALSE(image->hasVerifiedInk());
    EXPECT_FALSE(picture_ink(image));
    DocumentUndo::done(doc.get(), RC_("Undo", "Edit samples"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_TRUE(image->hasVerifiedInk());
    auto shown = picture_ink(image);
    ASSERT_TRUE(shown);
    EXPECT_EQ(shown->name, ink.name);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(image->hasVerifiedInk());
    EXPECT_FALSE(picture_ink(image));
}

TEST_F(SpotInkTest, InspectorResolvesImageHrefAfterFallbackEdits)
{
    using UI::Widget::picture_ink;
    SpotInk::Ink const ink{"Copper", Color(Type::RGB, {1, 0, 0})};
    std::string png;
    auto node = picture(ink, png, "href");
    ASSERT_TRUE(node);
    node->setAttribute("id", "photo");
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    auto const primary = png_uri(png);
    auto const check = [&](char const *name) {
        doc->ensureUpToDate();
        ASSERT_TRUE(picture_ink(image));
        ASSERT_STREQ(image->href, primary.c_str());
        image->updateRepr();
        EXPECT_STREQ(node->attribute(name), primary.c_str());
        auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(reopened);
        reopened->ensureUpToDate();
        auto const kept = picture_ink(cast<SPImage>(reopened->getObjectById("photo")));
        ASSERT_TRUE(kept);
        EXPECT_EQ(kept->name, ink.name);
    };
    // The fallback is unused while the primary attribute is present.
    node->setAttribute("xlink:href", "data:image/png;base64,QUJD");
    check("href");
    node->removeAttribute("xlink:href");
    check("href");
    node->setAttribute("xlink:href", primary);
    node->removeAttribute("href");
    check("xlink:href");
}

TEST_F(SpotInkTest, InspectorShowsStopTintIndependentlyOfOpacity)
{
    using namespace UI::Widget;
    SpotInk::Ink const ink{"Copper", Color(Type::RGB, {1, 0, 0})};
    auto swatch = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), ink)));
    ASSERT_TRUE(swatch);
    auto stop = swatch->getFirstStop();
    ASSERT_TRUE(stop);
    EXPECT_FALSE(stop_ink(nullptr));
    EXPECT_FALSE(stop_ink(stop));
    SpotInk::write(stop->getRepr(), ink);
    stop->setAttribute("style", "stop-color:#ff0000;stop-opacity:0.25");
    auto const shown = stop_ink(stop);
    ASSERT_TRUE(shown);
    EXPECT_EQ(shown->name, ink.name);
    EXPECT_NE(ink_description(*shown).raw().find("100%"), std::string::npos);
    stop->setAttribute("style", "stop-color:#0000ff");
    EXPECT_FALSE(stop_ink(stop));
}

TEST_F(SpotInkTest, SpotSwitchTurnsSwatchesIntoInksAndBack)
{
    auto swatch = sp_document_default_gradient_vector(doc.get(), Color(Type::CMYK, {0, 0, 0, 0.2}), 1, true);
    ASSERT_TRUE(swatch);
    swatch->setSwatch();
    ASSERT_TRUE(SpotInk::make_spot(doc.get(), swatch->getRepr(), "Varnish"));
    auto ink = SpotInk::read(swatch->getRepr());
    ASSERT_TRUE(ink);
    EXPECT_EQ(ink->name, "Varnish");
    EXPECT_NEAR(ink->tint, 1.0, 1e-9);
    EXPECT_TRUE(ink->alternate.isClose(Color(Type::CMYK, {0, 0, 0, 0.2}), 1e-6));

    EXPECT_EQ(SpotInk::make_process(doc.get(), *ink), 1);
    EXPECT_FALSE(SpotInk::read(swatch->getRepr()));
    EXPECT_TRUE(without_opacity(swatch->getFirstStop()->getColor()).isClose(Color(Type::CMYK, {0, 0, 0, 0.2}), 1e-6))
        << swatch->getFirstStop()->getColor().toString();
}

TEST_F(SpotInkTest, TurningOffATintReleasesTheInkInOneUndoStep)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
          <defs><linearGradient id="ramp">
            <stop offset="0" style="stop-color:device-cmyk(0 0 0 0.6);stop-opacity:0.4" proof:gradient-midpoint="0.25"/>
            <stop offset=".5"/>
            <stop offset="1" stop-color="#ff0000"/>
          </linearGradient></defs>
        </svg>)svg"sv);
    ASSERT_TRUE(doc);
    SpotInk::Ink const black{"Charcoal", Color(Type::CMYK, {0, 0, 0, 1})};
    SpotInk::Ink const half{black.name, black.alternate, .5};
    auto base = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), black)));
    auto tint = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), half)));
    auto ramp = cast<SPGradient>(doc->getObjectById("ramp"));
    ASSERT_TRUE(base && tint && ramp);
    auto first = ramp->getFirstStop();
    auto middle = first->getNextStop();
    auto last = middle->getNextStop();
    SpotInk::write(first->getRepr(), {black.name, black.alternate, .6});
    SpotInk::write(middle->getRepr(), half);
    SpotInk::write(last->getRepr(), black); // An obsolete label on an already recoloured stop.
    std::string png;
    auto image = picture(half, png);
    ASSERT_TRUE(image);
    std::string const original = image->attribute("proof:samples");
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    ASSERT_TRUE(GradientRendering::ink_ramp(ramp));
    ASSERT_TRUE(Ink::InkTable::build(*doc)->find(black.name));
    auto ink = SpotInk::read(tint->getRepr());
    ASSERT_TRUE(ink);
    bool refreshed = false;
    auto connection = base->connectModified([&](SPObject *, unsigned flags) {
        if (flags & SP_OBJECT_STYLE_MODIFIED_FLAG) refreshed = true;
    });
    ASSERT_EQ(SpotInk::make_process(doc.get(), *ink), 6);
    DocumentUndo::done(doc.get(), RC_("Undo", "Convert spot ink to process colour"), "");
    auto const check_process = [&] {
        doc->ensureUpToDate();
        EXPECT_TRUE(refreshed);
        EXPECT_FALSE(Ink::InkTable::build(*doc)->find(black.name));
        EXPECT_FALSE(GradientRendering::ink_ramp(ramp));
        EXPECT_TRUE(base->isSolid() && tint->isSolid());
        EXPECT_NEAR(tint->getFirstStop()->getColor()[3], .5, 1e-6);
        EXPECT_NEAR(first->getColor()[3], .6, 1e-6);
        EXPECT_NEAR(first->getColor().getOpacity(), .4, 1e-6);
        EXPECT_STREQ(first->getRepr()->attribute("proof:gradient-midpoint"), "0.25");
        EXPECT_NEAR(middle->getColor()[3], .5, 1e-6);
        EXPECT_STREQ(last->getRepr()->attribute("stop-color"), "#ff0000");
        EXPECT_FALSE(last->getRepr()->attribute("proof:ink"));
        EXPECT_EQ(image->attribute("xlink:href"), png_uri(png));
        auto const kept = RetainedSamples::read(*image, png, 3, 1);
        ASSERT_EQ(kept.state, RetainedSamples::State::Valid);
        EXPECT_FALSE(kept.ink);
        EXPECT_EQ(kept.pixels->model, RasterPixels::Model::CMYK);
        EXPECT_EQ(kept.pixels->colour, (std::vector<std::uint8_t>{0,0,0,128, 0,0,0,96, 0,0,0,0}));
        EXPECT_EQ(kept.pixels->alpha, (std::vector<std::uint8_t>{255, 127, 0}));
    };
    check_process();
    refreshed = false;
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_TRUE(refreshed);
    EXPECT_TRUE(SpotInk::read(base->getRepr()) && SpotInk::read(tint->getRepr()));
    EXPECT_TRUE(GradientRendering::ink_ramp(ramp));
    EXPECT_TRUE(SpotInk::recoloured(last->getRepr()));
    EXPECT_EQ(image->attribute("proof:samples"), original);
    auto const restored = RetainedSamples::read(*image, png, 3, 1);
    ASSERT_EQ(restored.state, RetainedSamples::State::Valid);
    ASSERT_TRUE(restored.ink);
    EXPECT_EQ(restored.ink->tint, .5);
    refreshed = false;
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check_process();
    connection.disconnect();
    auto saved = sp_repr_save_buf(doc->getReprDoc()).raw();
    EXPECT_EQ(saved.find("proof:ink"), std::string::npos);
    auto reopened = SPDocument::createNewDocFromMem(saved);
    ASSERT_TRUE(reopened);
    auto obj = reopened->getObjectById(image->attribute("id"));
    ASSERT_TRUE(obj);
    EXPECT_EQ(RetainedSamples::read(*obj->getRepr(), png, 3, 1).state, RetainedSamples::State::Valid);
}

TEST_F(SpotInkTest, SwitchingOnAgainTakesOnlyThisSwatchAndKeepsItsOpacity)
{
    // Read presentation attributes as on opening a file. Live stop edits use style instead.
    doc = SPDocument::createNewDocFromMem(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
             xmlns:proof="urn:x-proof:document:1" width="100" height="100">
          <defs><linearGradient id="half" inkscape:swatch="solid" proof:ink="Leaf"
              proof:ink-alternate="device-cmyk(1 0 1 0)" proof:ink-tint="0.5">
            <stop offset="0" stop-color="device-cmyk(0.5 0 0.5 0)" stop-opacity="0.375"/>
          </linearGradient></defs>
        </svg>)svg"sv);
    ASSERT_TRUE(doc);
    SpotInk::Ink const ink{"Leaf", Color(Type::CMYK, {1, 0, 1, 0})};
    auto const id = SpotInk::ensure(doc.get(), ink);
    auto tint = cast<SPGradient>(doc->getObjectById("half"));
    ASSERT_TRUE(tint);
    auto stop = tint->getFirstStop();
    ASSERT_TRUE(stop);
    ASSERT_NEAR(stop->getColor().getOpacity(), .375, 1e-6);
    ASSERT_NEAR(stop->getColor()[0], .5, 1e-6);
    ASSERT_EQ(SpotInk::make_process(doc.get(), ink), 2);
    ASSERT_TRUE(SpotInk::make_spot(doc.get(), tint->getRepr(), "New leaf"));
    auto const made = SpotInk::read(tint->getRepr());
    ASSERT_TRUE(made);
    EXPECT_EQ(made->name, "New leaf");
    EXPECT_EQ(made->tint, 1);
    EXPECT_TRUE(made->alternate.isClose(Color(Type::CMYK, {.5, 0, .5, 0}), 1e-6));
    EXPECT_FALSE(SpotInk::read(doc->getObjectById(id)->getRepr()));
    EXPECT_EQ(SpotInk::make_process(doc.get(), *made), 1);
    doc->ensureUpToDate();
    EXPECT_NEAR(stop->getColor().getOpacity(), .375, 1e-6);
    EXPECT_NEAR(stop->getColor()[0], .5, 1e-6);
}

TEST_F(SpotInkTest, LiveStopPresentationAttributesFollowStylePrecedenceAndUndo)
{
    SpotInk::Ink const ink{"Leaf", Color(Type::CMYK, {1, 0, 1, 0})};
    auto const id = SpotInk::ensure(doc.get(), ink);
    auto swatch = cast<SPGradient>(doc->getObjectById(id));
    ASSERT_TRUE(swatch);
    auto stop = swatch->getFirstStop();
    ASSERT_TRUE(stop);
    ASSERT_EQ(SpotInk::make_process(doc.get(), ink), 1);
    DocumentUndo::done(doc.get(), RC_("Undo", "Convert spot ink to process colour"), "");
    auto const check = [&](double cyan, double opacity) {
        doc->ensureUpToDate();
        EXPECT_NEAR(stop->getColor()[0], cyan, 1e-6);
        EXPECT_NEAR(stop->getColor().getOpacity(), opacity, 1e-6);
    };
    stop->setAttribute("stop-color", "device-cmyk(0.25 0 0.25 0)");
    stop->setAttribute("stop-opacity", "0.625");
    check(1, 1); // Inline style wins.
    stop->removeAttribute("style");
    check(.25, .625);
    DocumentUndo::done(doc.get(), RC_("Undo", "Edit stop"), "");
    stop->setAttribute("stop-color", "device-cmyk(0.5 0 0.5 0)");
    stop->setAttribute("stop-opacity", "0.375");
    check(.5, .375);
    DocumentUndo::done(doc.get(), RC_("Undo", "Edit stop"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(.25, .625);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(.5, .375);
}

TEST_F(SpotInkTest, ConvertOnlyThisDefinitionAndKeepTheRGBPicture)
{
    SpotInk::Ink const green{"Leaf", Color(Type::RGB, {0, 1, 0})};
    auto const id = SpotInk::ensure(doc.get(), green);
    auto const other = SpotInk::ensure(doc.get(), {green.name, Color(Type::RGB, {0, 0, 1})});
    auto const same = SpotInk::ensure(doc.get(), {"Forest", green.alternate});
    std::string png;
    auto image = picture(green, png, "href");
    ASSERT_TRUE(image);
    ASSERT_EQ(SpotInk::make_process(doc.get(), green), 2);
    doc->ensureUpToDate();
    EXPECT_FALSE(SpotInk::read(doc->getObjectById(id)->getRepr()));
    EXPECT_TRUE(SpotInk::read(doc->getObjectById(other)->getRepr()));
    EXPECT_TRUE(SpotInk::read(doc->getObjectById(same)->getRepr()));
    EXPECT_EQ(image->attribute("href"), png_uri(png));
    EXPECT_FALSE(SpotInk::read(image));
    EXPECT_FALSE(image->attribute("proof:samples-for"));
    EXPECT_EQ(RetainedSamples::read(*image, png, 3, 1).state, RetainedSamples::State::Absent);
}

TEST_F(SpotInkTest, LabPictureUsesEachTintInACmykDocument)
{
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    SpotInk::Ink const book{"Violet", Color(Type::LAB, {.4, 178. / 255, 68. / 255}), .75};
    SpotInk::ensure(doc.get(), book);
    std::string png;
    auto image = picture(book, png);
    ASSERT_TRUE(image);
    auto const ink = SpotInk::read(image);
    ASSERT_TRUE(ink);
    ASSERT_EQ(SpotInk::make_process(doc.get(), *ink), 2);
    auto const kept = RetainedSamples::read(*image, png, 3, 1);
    ASSERT_EQ(kept.state, RetainedSamples::State::Valid);
    ASSERT_EQ(kept.pixels->model, RasterPixels::Model::CMYK);
    unsigned channel = 0;
    for (int grey : {0, 63, 255}) {
        auto const tint = SpotInk::display_color(ink->alternate, ink->tint * (255 - grey) / 255.);
        auto const expected = tint.converted(Type::CMYK);
        ASSERT_TRUE(expected);
        for (unsigned i = 0; i < 4; ++i) {
            EXPECT_EQ(kept.pixels->colour.at(channel++), std::lround(255 * std::clamp((*expected)[i], 0., 1.)));
        }
    }
}

TEST_F(SpotInkTest, ProcessSpot16KeepsStraightCoverageAndRoundsOnce)
{
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    SpotInk::Ink const base{"Marine", Color(Type::CMYK, {1, .5, .25, .125})};
    SpotInk::Ink const partial{base.name, base.alternate, .75};
    auto const swatch = SpotInk::ensure(doc.get(), base);
    std::vector<std::uint16_t> const gray{0, 1, 0x7f00, 0x7f01, 0x8000, 65533, 65534, 65535};
    std::vector<std::uint16_t> const alpha{0, 1, 0x8001, 0x8000, 0x7f01, 0x7f00, 65534, 65535};
    std::string samples, coverage, png;
    std::vector<std::uint16_t> expected;
    for (auto value : gray) {
        put16(samples, value);
        // 3/4 tint times the four channel fractions. At grey 65534,
        // rounding the tinted amount before multiplying would add magenta.
        for (unsigned denom : {4, 8, 16, 32}) {
            expected.push_back((3u * (65535 - value) + denom / 2) / denom);
        }
    }
    for (auto value : alpha) put16(coverage, value);
    auto const tiff = device16_tiff(8, 1, samples, 1, 0, coverage);
    ASSERT_TRUE(tiff);
    auto image = picture_from_tiff(partial, png, *tiff, "href");
    ASSERT_TRUE(image);
    image->setAttribute("id", "marine");
    doc->ensureUpToDate();
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    ASSERT_EQ(SpotInk::make_process(doc.get(), base), 2);
    DocumentUndo::done(doc.get(), RC_("Undo", "Convert spot ink to process colour"), "");

    auto check = [&](SPDocument &document) {
        document.ensureUpToDate();
        auto object = document.getObjectById("marine");
        ASSERT_TRUE(object);
        auto node = object->getRepr();
        EXPECT_EQ(node->attribute("href"), png_uri(png));
        EXPECT_EQ(node->attribute("proof:samples-for"), RetainedSamples::binding(png, false));
        EXPECT_FALSE(SpotInk::read(node));
        auto const kept = RetainedSamples::read(*node, png, 8, 1);
        ASSERT_EQ(kept.state, RetainedSamples::State::Valid);
        ASSERT_FALSE(kept.ink);
        ASSERT_EQ(kept.pixels->model, RasterPixels::Model::CMYK);
        ASSERT_EQ(kept.pixels->bits, 16);
        auto words = [](auto const &bytes) {
            std::vector<std::uint16_t> result(bytes.size() / 2);
            if (!result.empty()) std::memcpy(result.data(), bytes.data(), result.size() * 2);
            return result;
        };
        EXPECT_EQ(words(kept.pixels->colour), expected);
        EXPECT_EQ(words(kept.pixels->alpha), alpha);
    };
    check(*doc);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    auto original = RetainedSamples::read(*image, png, 8, 1);
    ASSERT_EQ(original.state, RetainedSamples::State::Valid);
    ASSERT_TRUE(original.ink);
    EXPECT_DOUBLE_EQ(original.ink->tint, partial.tint);
    EXPECT_EQ(original.tiff, *tiff);
    EXPECT_TRUE(SpotInk::read(doc->getObjectById(swatch)->getRepr()));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(SpotInkTest, ProcessSpot16KeepsKOnlyAndRefusesAStaleSibling)
{
    SpotInk::Ink const ink{"Slate", Color(Type::CMYK, {0, 0, 0, 1}), .99995};
    SpotInk::ensure(doc.get(), ink);
    std::string samples, png, other_png;
    for (auto value : {0, 0x7f00, 0x7f01, 65534}) put16(samples, value);
    auto const tiff = device16_tiff(4, 1, samples, 1, 0);
    ASSERT_TRUE(tiff);
    auto image = picture_from_tiff(ink, png, *tiff);
    auto other = picture(ink, other_png);
    ASSERT_TRUE(image && other);
    other->setAttribute("proof:samples-for", "stale-ink");
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(SpotInk::make_process(doc.get(), ink), 0);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    other->setAttribute("proof:samples-for", RetainedSamples::binding(other_png, true));
    ASSERT_EQ(SpotInk::make_process(doc.get(), ink), 3);
    auto const kept = RetainedSamples::read(*image, png, 4, 1);
    ASSERT_EQ(kept.state, RetainedSamples::State::Valid);
    ASSERT_EQ(kept.pixels->bits, 16);
    EXPECT_TRUE(kept.pixels->alpha.empty());
    // Even in an RGB drawing the original black-only definition is exact.
    std::uint16_t const expected[]{0, 0, 0, 65532, 0, 0, 0, 33021, 0, 0, 0, 33020, 0, 0, 0, 1};
    ASSERT_EQ(kept.pixels->colour.size(), sizeof(expected));
    EXPECT_EQ(std::memcmp(kept.pixels->colour.data(), expected, sizeof(expected)), 0);
    auto const sibling = RetainedSamples::read(*other, other_png, 3, 1);
    ASSERT_EQ(sibling.state, RetainedSamples::State::Valid);
    EXPECT_EQ(sibling.pixels->bits, 8);
    EXPECT_FALSE(sibling.ink);
}

TEST_F(SpotInkTest, ProcessSpot16RefusesNonCmykWithoutReducingTheFamily)
{
    auto const tiff = device16_tiff(3, 1, std::string("\0\x01\x7f\x01\xff\xfe", 6), 1, 0);
    ASSERT_TRUE(tiff);
    for (auto const &ink : {SpotInk::Ink{"Red", Color(Type::RGB, {1, 0, 0})},
                            SpotInk::Ink{"Violet", Color(Type::LAB, {.4, 178. / 255, 68. / 255})}}) {
        SCOPED_TRACE(ink.name);
        SpotInk::ensure(doc.get(), ink);
        std::string png;
        ASSERT_TRUE(picture(ink, png));
        auto wide = picture_from_tiff(ink, png, *tiff);
        ASSERT_TRUE(wide);
        auto const actual = SpotInk::read(wide);
        ASSERT_TRUE(actual);
        for (auto mode : {"RGB", "CMYK"}) {
            doc->getReprRoot()->setAttribute("proof:color-mode", mode);
            doc->ensureUpToDate();
            auto const before = sp_repr_save_buf(doc->getReprDoc());
            EXPECT_EQ(SpotInk::make_process(doc.get(), *actual), 0);
            EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
        }
    }
}

TEST_F(SpotInkTest, StaleOrLinkedPictureLeavesEntireInkUnchanged)
{
    SpotInk::Ink const cyan{"Cyan ink", Color(Type::CMYK, {1, 0, 0, 0})};
    SpotInk::ensure(doc.get(), cyan);
    std::string png;
    ASSERT_TRUE(picture(cyan, png));
    auto second = picture(cyan, png);
    ASSERT_TRUE(second);
    auto const unchanged = [&] {
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        EXPECT_EQ(SpotInk::make_process(doc.get(), cyan), 0);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    };
    second->setAttribute("proof:samples-for", "stale-ink");
    unchanged();
    second->setAttribute("proof:samples-for", RetainedSamples::binding(png, true));
    second->setAttribute("xlink:href", "linked.png");
    unchanged();
}

TEST_F(SpotInkTest, CleanupKeepsAnEditableSwatchForPicturesAndStops)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
          <defs><linearGradient id="ramp">
            <stop offset="0" stop-color="device-cmyk(0.5 0 0.5 0)"/>
            <stop offset="1" stop-color="#ff0000"/>
          </linearGradient></defs>
          <rect width="40" height="40" fill="url(#ramp)"/>
          <rect id="flat" x="50" width="40" height="40"/>
        </svg>)svg"sv);
    ASSERT_TRUE(doc);
    SpotInk::Ink const leaf{"Leaf", Color(Type::CMYK, {1, 0, 1, 0})};
    SpotInk::Ink const half{leaf.name, leaf.alternate, .5};
    SpotInk::Ink const old{"Old", Color(Type::CMYK, {1, 0, 0, 0})};
    SpotInk::Ink const shadow{"Shadow", Color(Type::CMYK, {0, 0, 0, 1}), .4};
    auto const base = SpotInk::ensure(doc.get(), leaf);
    auto const tint = SpotInk::ensure(doc.get(), half);
    auto const conflict = SpotInk::ensure(doc.get(), {leaf.name, old.alternate});
    auto const former = SpotInk::ensure(doc.get(), old);
    auto const picture_only = SpotInk::ensure(doc.get(), shadow);
    auto const direct = SpotInk::ensure(doc.get(), {"Flat", old.alternate});
    auto const swatch = [&](std::string const &id) { return cast<SPGradient>(doc->getObjectById(id)); };
    auto stop = swatch("ramp")->getFirstStop();
    SpotInk::write(stop->getRepr(), half);
    SpotInk::write(stop->getNextStop()->getRepr(), old); // A recoloured stop no longer uses it.
    auto rect = cast<SPItem>(doc->getObjectById("flat"));
    rect->setAttribute("style", "fill:url(#" + direct + ")");
    std::string png;
    ASSERT_TRUE(picture(shadow, png));
    EXPECT_TRUE(sp_find_replacement_swatch(doc.get(), swatch(base))) << "Another editable tint is available";
    EXPECT_EQ(sp_cleanup_document_swatches(doc.get()), 3);
    doc->ensureUpToDate();
    ASSERT_TRUE(swatch(base) && swatch(picture_only) && swatch(direct));
    EXPECT_FALSE(swatch(tint) || swatch(conflict) || swatch(former));
    EXPECT_FALSE(sp_find_replacement_swatch(doc.get(), swatch(base)));
    EXPECT_FALSE(sp_find_replacement_swatch(doc.get(), swatch(picture_only)));
    ASSERT_TRUE(sp_can_delete_swatch(swatch(direct)));
    auto replacement = sp_find_replacement_swatch(doc.get(), swatch(direct));
    ASSERT_TRUE(replacement);
    sp_delete_item_swatch(rect, FILL, swatch(direct), replacement);
    doc->ensureUpToDate();
    EXPECT_FALSE(swatch(direct));
    EXPECT_EQ(sp_item_get_gradient(rect, true), replacement);
}

TEST(SpotPaletteTest, AseKeepsSpotFlag)
{
    std::string ase = "ASEF";
    put16(ase, 1);
    put16(ase, 0);
    put32(ase, 2); // two colour blocks
    for (auto [name, type] : {std::pair{"PANTONE 185 C"s, 1u}, std::pair{"Process Red"s, 2u}}) {
        std::string block;
        put_utf16(block, name, true);
        block += "CMYK";
        for (float v : {0.0f, 0.93f, 0.79f, 0.0f}) {
            put_float(block, v);
        }
        put16(block, type);
        put16(ase, 0x0001);
        put32(ase, block.size());
        ase += block;
    }
    auto result = UI::Dialog::load_palette(write_temp("proof-spot-test.ase", ase));
    ASSERT_TRUE(result.palette) << result.error_message;
    auto const &colors = result.palette->colors;
    ASSERT_EQ(colors.size(), 2u);
    auto spot = std::get_if<UI::Dialog::PaletteFileData::SpotColor>(&colors[0]);
    ASSERT_TRUE(spot);
    EXPECT_EQ(spot->color.getName(), "PANTONE 185 C");
    EXPECT_NEAR(spot->color[1], 0.93, 1e-6);
    auto process = std::get_if<Color>(&colors[1]);
    ASSERT_TRUE(process) << "type 2 (normal) must stay a plain colour";
    EXPECT_EQ(process->getName(), "Process Red");
}

TEST(SpotPaletteTest, AseLabUsesActualAB)
{
    // ORACAL 641 "010 (641)" (white) exactly as stored: L as a fraction, a and b as actual values.
    std::string ase = "ASEF";
    put16(ase, 1);
    put16(ase, 0);
    put32(ase, 1);
    std::string block;
    put_utf16(block, "010 (641)", true);
    block += "LAB ";
    for (float v : {0.9249f, -0.157f, -2.6159f}) {
        put_float(block, v);
    }
    put16(block, 0); // global
    put16(ase, 0x0001);
    put32(ase, block.size());
    ase += block;

    auto result = UI::Dialog::load_palette(write_temp("proof-lab-test.ase", ase));
    ASSERT_TRUE(result.palette) << result.error_message;
    auto white = std::get_if<Color>(&result.palette->colors[0]);
    ASSERT_TRUE(white);
    ASSERT_EQ(white->getSpace()->getType(), Type::LAB);
    EXPECT_NEAR(white->get(0) * 100, 92.49, 1e-3);
    EXPECT_NEAR(white->get(1) * 255 - 128, -0.157, 1e-3);
    EXPECT_NEAR(white->get(2) * 255 - 128, -2.6159, 1e-3);
    auto rgb = white->converted(Type::RGB);
    ASSERT_TRUE(rgb);
    for (int i = 0; i < 3; ++i) {
        EXPECT_GT(rgb->get(i), 0.85) << "channel " << i << " should be near white, not cyan";
    }
}

namespace {

// Palette records as Illustrator 29 writes them (modelled on KZ_Colors.ai and Difficult_Spot.ai).
constexpr auto AI_PALETTE = R"(%AI5_BeginPalette
0 0 Pb
%AI17_Begin_Content_if_version_gt:24 15
1 1 1 1 ([Registration]) 0 Xs
([Registration])
Pc
%AI17_Alternate_Content
0 0 0 1 (Fallback Should Not Appear) 0 0 Xk
(Fallback Should Not Appear)
Pc
%AI17_End_Versioned_Content
0 0 0 0 k
(White)
Pc
Bb
2 (White, Black) 0 0 0 1 1 0 0 1 0 0 1 Bg
0 BB
(White, Black)
Pc
1 (Brand) 1 Pg
0.05 1 0.45 0.22 (Brand Red) 0 0 Xk
(Brand Red)
Pc
0.5 0.36 0.34 0.09 0.129 0.369 0.561 (Signalblau) 0 1 Xx
(Signalblau)
Pc
0.05 0.1 0.68 0 87.8431 0 59 (PANTONE 2004 CP) 0 2 Xx
(PANTONE 2004 CP)
Pc
0.05 0.1 0.68 0 87.8431 0 59 (PANTONE 2004 CP) 0.5 2 Xx
(PANTONE 2004 CP 50%)
Pc
0.2 0.2 0.5 0 0.792 0.749 0.557 (Gr\374nbeige) 0 1 Xx
(Gr\374nbeige)
Pc
PB
%AI5_EndPalette
)"sv;

/// The expected palette, shared by the parser test and the real-file tests.
void expect_ai_fixture_palette(UI::Dialog::PaletteFileData const &palette)
{
    using Data = UI::Dialog::PaletteFileData;
    auto const &c = palette.colors;
    ASSERT_EQ(c.size(), 7u) << "White, group, Brand Red and 4 spot inks; registration, gradient and fallback skipped";

    auto white = std::get_if<Color>(&c[0]);
    ASSERT_TRUE(white);
    EXPECT_EQ(white->getName(), "White");
    EXPECT_EQ(white->getSpace()->getType(), Type::CMYK);

    auto group = std::get_if<Data::GroupStart>(&c[1]);
    ASSERT_TRUE(group);
    EXPECT_EQ(group->name, "Brand");

    auto global = std::get_if<Color>(&c[2]);
    ASSERT_TRUE(global) << "global process colours are plain colours";
    EXPECT_EQ(global->getName(), "Brand Red");
    EXPECT_NEAR((*global)[3], 0.22, 1e-9);

    auto rgb_spot = std::get_if<Data::SpotColor>(&c[3]);
    ASSERT_TRUE(rgb_spot);
    EXPECT_EQ(rgb_spot->color.getName(), "Signalblau");
    EXPECT_EQ(rgb_spot->color.getSpace()->getType(), Type::RGB);
    EXPECT_NEAR(rgb_spot->color[2], 0.561, 1e-9);
    EXPECT_NEAR(rgb_spot->tint, 1.0, 1e-9);

    auto lab_spot = std::get_if<Data::SpotColor>(&c[4]);
    ASSERT_TRUE(lab_spot);
    EXPECT_EQ(lab_spot->color.getName(), "PANTONE 2004 CP");
    EXPECT_EQ(lab_spot->color.getSpace()->getType(), Type::LAB);
    EXPECT_NEAR(lab_spot->color[0] * 100, 87.8431, 1e-6);
    EXPECT_NEAR(lab_spot->color[2] * 255 - 128, 59, 1e-6);

    auto tint_spot = std::get_if<Data::SpotColor>(&c[5]);
    ASSERT_TRUE(tint_spot);
    EXPECT_EQ(tint_spot->color.getName(), "PANTONE 2004 CP") << "tint swatches keep the ink's name";
    EXPECT_NEAR(tint_spot->tint, 0.5, 1e-9) << "AI tint operand 0.5 means 50%";

    auto umlaut = std::get_if<Data::SpotColor>(&c[6]);
    ASSERT_TRUE(umlaut);
    EXPECT_EQ(umlaut->color.getName(), "Gr\xc3\xbcnbeige") << "Windows-1252 names decode to UTF-8";
}

} // namespace

TEST(AiPaletteTest, ParsesIllustratorPaletteRecords)
{
    UI::Dialog::PaletteFileData palette;
    ASSERT_TRUE(UI::Dialog::parse_ai_palette(AI_PALETTE, palette));
    expect_ai_fixture_palette(palette);

    UI::Dialog::PaletteFileData empty;
    EXPECT_FALSE(UI::Dialog::parse_ai_palette("%!PS-Adobe-3.0\n%%EOF\n", empty));
}

TEST(AiPaletteTest, IncompleteLibrariesAreRefusedAndNamesRemainIntact)
{
    std::string const colors = "0 0 0 1 k\n(Dark)\nPc\n0 0 0 0 k\n(Paper %AI5_EndPalette sample)\nPc\n"
                               "1 0 0 0 k\n(Sky)\nPc\n";
    std::string const start = "%!PS-3.0\r\n%AI5_BeginPalette\r\n0 0 Pb\n";
    std::string const end = "PB\r\t%AI5_EndPalette\r";
    UI::Dialog::PaletteFileData palette;
    EXPECT_FALSE(UI::Dialog::parse_ai_palette("(%AI5_BeginPalette)\n" + colors + end, palette));
    EXPECT_FALSE(UI::Dialog::parse_ai_palette(start + colors, palette));
    EXPECT_TRUE(palette.colors.empty());
    ASSERT_TRUE(UI::Dialog::parse_ai_palette(start + colors + end, palette));
    ASSERT_EQ(palette.colors.size(), 3u);
    EXPECT_EQ(std::get<Color>(palette.colors[1]).getName(), "Paper %AI5_EndPalette sample");
    EXPECT_EQ(std::get<Color>(palette.colors[2]).getName(), "Sky");

    auto result = UI::Dialog::load_palette(write_temp("proof-short-swatches.ai", start + colors));
    EXPECT_FALSE(result.palette);
    EXPECT_NE(result.error_message.find("incomplete"), std::string::npos);
}

TEST(AiPaletteTest, LoadsZstandardAndZlibSwatchLibraries)
{
    // cs-header: a plain header and thumbnail before %AI12_CompressedData, over three
    // streams, as CS3 to CC 2017 write it. zstd-frames: two Zstandard frames (the palette is
    // in the second) and zero padding.
    for (auto name : {"proof-ai-swatches-zstd.ai", "proof-ai-swatches-zlib.ai", "proof-ai-swatches-cs-header.ai",
                      "proof-ai-swatches-zstd-frames.ai"}) {
        SCOPED_TRACE(name);
        auto result = UI::Dialog::load_palette(std::string(INKSCAPE_TESTS_DIR) + "/data/" + name);
        ASSERT_TRUE(result.palette) << result.error_message;
        EXPECT_EQ(result.palette->name.raw(), std::string(name).substr(0, std::string(name).size() - 3));
        expect_ai_fixture_palette(*result.palette);
    }
}

// Diagnostic, not part of the normal run: dump a real library loaded by PROOF so it can be
// compared with Illustrator's Swatches panel. Run with --gtest_also_run_disabled_tests and
// PROOF_AI_SWATCH_FILE=<path to .ai/.ase/.acb>.
TEST(AiPaletteTest, DISABLED_DumpPaletteFromEnvironment)
{
    auto const path = g_getenv("PROOF_AI_SWATCH_FILE");
    ASSERT_TRUE(path) << "set PROOF_AI_SWATCH_FILE";
    auto result = UI::Dialog::load_palette(path);
    ASSERT_TRUE(result.palette) << result.error_message;
    for (auto const &entry : result.palette->colors) {
        if (auto group = std::get_if<UI::Dialog::PaletteFileData::GroupStart>(&entry)) {
            std::printf("GROUP|%s\n", group->name.c_str());
        } else if (auto color = std::get_if<Color>(&entry)) {
            std::printf("COLOR|%s|%s\n", color->getName().c_str(), color->toString(false).c_str());
        } else if (auto spot = std::get_if<UI::Dialog::PaletteFileData::SpotColor>(&entry)) {
            std::printf("SPOT|%s|%s|%g\n", spot->color.getName().c_str(), spot->color.toString(false).c_str(),
                        spot->tint);
        }
    }
}

TEST(AiPaletteTest, RejectsNonIllustratorFiles)
{
    auto result = UI::Dialog::load_palette(write_temp("proof-not-ai.ai", "%PDF-1.4\nnot really a pdf\n"));
    EXPECT_FALSE(result.palette);
    EXPECT_FALSE(result.error_message.empty());
}

TEST(SpotPaletteTest, AcbSpotBookMarksEveryColour)
{
    auto book = [](std::string const &marker) {
        std::string acb = "8BCB";
        put16(acb, 1);    // version
        put16(acb, 3000); // book id
        put_utf16(acb, "$$$/Title=PROOF Test Book", false);
        put_utf16(acb, "$$$/Prefix=PROOF ", false);
        put_utf16(acb, "$$$/Suffix= C", false);
        put_utf16(acb, "", false);
        put16(acb, 1); // colour count
        put16(acb, 7); // columns
        put16(acb, 0); // page offset
        put16(acb, 7); // Lab
        put_utf16(acb, "185", false);
        acb += "185C  ";
        acb += static_cast<char>(0x7f); // L ~ 50
        acb += static_cast<char>(0xd0); // a ~ +80
        acb += static_cast<char>(0xb0); // b ~ +48
        return acb + marker;
    };

    auto spot = UI::Dialog::load_palette(write_temp("proof-spot-test.acb", book("spflspot")));
    ASSERT_TRUE(spot.palette) << spot.error_message;
    ASSERT_EQ(spot.palette->colors.size(), 1u);
    auto ink = std::get_if<UI::Dialog::PaletteFileData::SpotColor>(&spot.palette->colors[0]);
    ASSERT_TRUE(ink);
    EXPECT_EQ(ink->color.getName(), "PROOF 185 C");
    EXPECT_EQ(ink->color.getSpace()->getType(), Type::LAB);

    auto process = UI::Dialog::load_palette(write_temp("proof-process-test.acb", book("spflproc")));
    ASSERT_TRUE(process.palette) << process.error_message;
    EXPECT_TRUE(std::get_if<Color>(&process.palette->colors[0]));
}

TEST_F(SpotInkTest, InspectorWidgetsRefreshWithoutChangingArt)
{
    using namespace Inkscape::UI::Widget;
    if (g_strcmp0(g_getenv("INKSCAPE_TEST_GUI"), "1") != 0) {
        GTEST_SKIP() << "GUI test: set INKSCAPE_TEST_GUI=1";
    }
    if (!gtk_init_check()) GTEST_SKIP() << "GTK unavailable";
    Gtk::init_gtkmm_internals();
    Inkscape::UI::Widget::register_all();
    Extension::init();
    // ImageProperties subscribes to the theme. The headless fixture has none.
    struct LocalTheme {
        Inkscape::UI::ThemeContext context;
        Inkscape::UI::ThemeContext *previous = INKSCAPE.themecontext;
        LocalTheme() { INKSCAPE.themecontext = &context; }
        ~LocalTheme() { INKSCAPE.themecontext = previous; }
    } local_theme;

    SpotInk::Ink const ink{"Blue & <Foil>", Color(Type::CMYK, {1, 0, 0, 0}), .375};
    std::string png;
    auto node = picture(ink, png);
    ASSERT_TRUE(node);
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    ImageProperties panel;
    auto *readout = dynamic_cast<InkInspector*>(panel.get_main().get_child_at(2, 1));
    ASSERT_NE(readout, nullptr);
    EXPECT_FALSE(readout->get_visible());
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    panel.update(image);
    EXPECT_TRUE(readout->get_visible());
    EXPECT_EQ(readout->get_text().raw(), ink_description(ink).raw());
    EXPECT_TRUE(readout->get_selectable());
    panel.update(nullptr);
    EXPECT_FALSE(readout->get_visible());
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    panel.update(image);

    // A rename leaves the preview pixels alone. No re-selection is needed.
    auto renamed = ink;
    renamed.name = "A new <green> & colour";
    ASSERT_EQ(SpotInk::rename(doc.get(), ink, renamed.name), 1);
    doc->ensureUpToDate();
    for (int i = 0; i < 200 && readout->pending(); ++i) g_main_context_iteration(nullptr, false);
    EXPECT_FALSE(readout->pending());
    EXPECT_EQ(readout->get_text().raw(), ink_description(renamed).raw());
    ASSERT_EQ(SpotInk::rename(doc.get(), renamed, ink.name), 1);
    doc->ensureUpToDate();
    panel.update(image);
    EXPECT_EQ(readout->get_text().raw(), ink_description(ink).raw());

    // Corrupted retained samples invalidate the readout even on the same PNG.
    std::string const original_samples = node->attribute("proof:samples");
    node->setAttribute("proof:samples", "data:image/tiff;base64,QUJD");
    panel.update(image);
    EXPECT_FALSE(readout->get_visible());
    node->setAttribute("proof:samples", original_samples);
    panel.update(image);
    EXPECT_FALSE(readout->get_visible());
    // The image's display notification must restore the label without
    // requiring the user to reselect the picture.
    doc->ensureUpToDate();
    EXPECT_TRUE(readout->get_visible());
    EXPECT_EQ(readout->get_text().raw(), ink_description(ink).raw());
    node->setAttribute("proof:samples-for", "stale");
    panel.update(image);
    EXPECT_FALSE(readout->get_visible());
    panel.update(nullptr);

    // Feed the actual panel a three-megapixel picture. Moving and reselecting
    // it should only require the small thumbnail and ink metadata.
    constexpr int width = 2048, height = 1536;
    std::string ramp(width * height, '\0');
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) ramp[y * width + x] = static_cast<char>((x / 8 + y / 4) & 255);
    }
    auto large_tiff = samples_tiff(width, height, ramp, 1);
    ASSERT_TRUE(large_tiff);
    auto large_node = picture_from_tiff(ink, png, *large_tiff);
    ASSERT_TRUE(large_node);
    auto large = cast<SPImage>(doc->getObjectByRepr(large_node));
    ASSERT_TRUE(large);
    ASSERT_TRUE(large->hasVerifiedInk());
    auto const original_display = large->pixbuf;
    for (int x = 0; x < 4; ++x) {
        large_node->setAttribute("x", std::to_string(x));
        doc->ensureUpToDate();
        panel.update(large);
        EXPECT_TRUE(readout->get_visible());
        EXPECT_EQ(readout->get_text().raw(), ink_description(ink).raw());
        EXPECT_EQ(large->pixbuf, original_display);
        if (x == 1) panel.update(nullptr);
    }
    panel.update(nullptr);

    SpotInk::Ink const other{"Copper", Color(Type::RGB, {1, 0, 0})};
    auto swatch = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), other)));
    ASSERT_TRUE(swatch);
    auto stop = swatch->getFirstStop();
    ASSERT_TRUE(stop);
    SpotInk::write(stop->getRepr(), other);
    stop->setAttribute("style", "stop-color:#ff0000;stop-opacity:0.25");
    doc->ensureUpToDate();
    InkInspector label;
    GradientWithStops view;
    view.signal_stop_info().connect([&](SPStop *s) { label.set_source(s); });
    view.set_gradient(swatch);
    view.set_focused_stop(0);
    EXPECT_TRUE(label.get_visible());
    EXPECT_EQ(label.get_text().raw(), ink_description(other).raw());
    stop->setAttribute("proof:ink", "New copper");
    for (int i = 0; i < 200 && label.pending(); ++i) g_main_context_iteration(nullptr, false);
    EXPECT_FALSE(label.pending());
    EXPECT_NE(label.get_text().raw().find("New copper"), std::string::npos);
    view.set_focused_stop(-1);
    EXPECT_FALSE(label.get_visible());
    view.set_focused_stop(0);
    EXPECT_TRUE(label.get_visible());
    stop->setAttribute("proof:ink", "Second rename");
    view.set_gradient(nullptr);
    EXPECT_FALSE(label.pending());
    EXPECT_FALSE(label.get_visible());

    // Exercise the actual panel, with two paints sharing a vector. Looking
    // at either stop used to fork it, leaving the readout on the old vector.
    constexpr auto svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:proof="urn:x-proof:document:1">
          <defs><linearGradient id="ramp">
            <stop id="left" offset="0" stop-color="#ffffff"/>
            <stop id="right" offset="1" stop-color="#ff0000" stop-opacity=".25"
                  proof:ink="Copper" proof:ink-alternate="#ff0000"/>
          </linearGradient>
          <radialGradient id="stroke" xlink:href="#ramp"/></defs>
          <rect id="one" width="20" height="10" fill="url(#ramp)" stroke="url(#stroke)"/>
        </svg>)svg"sv;
    auto shared = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(shared);
    shared->ensureUpToDate();
    auto rect = cast<SPItem>(shared->getObjectById("one"));
    ASSERT_TRUE(rect);
    auto radial = getGradient(rect, FOR_STROKE);
    ASSERT_TRUE(radial);
    ASSERT_EQ(radial->getVector(), getGradient(rect, FOR_FILL));
    ASSERT_GT(radial->getVector()->hrefcount, 1u);
    auto const before = sp_repr_save_buf(shared->getReprDoc());
    GradientEditor editor("/gradient-editor", Type::HSL, true, false);
    InkInspector *info = nullptr;
    for (auto widget = editor.getColorBox().get_first_child(); widget; widget = widget->get_next_sibling()) {
        if (auto child = dynamic_cast<InkInspector *>(widget)) info = child;
    }
    ASSERT_TRUE(info);
    editor.setGradient(radial);
    editor.selectStop(radial->getVector()->getFirstStop());
    EXPECT_FALSE(info->get_visible());
    editor.selectStop(sp_last_stop(radial->getVector()));
    EXPECT_TRUE(info->get_visible());
    EXPECT_EQ(info->get_text().raw(), ink_description(other).raw());
    EXPECT_EQ(sp_repr_save_buf(shared->getReprDoc()), before);

    auto const pick = GradientStopHandle{rect, POINT_RG_R2, 1, FOR_STROKE};
    ASSERT_EQ(sp_gradient_assign_stop_ink({pick}, ink), GradientStopInkResult::Changed);
    DocumentUndo::done(shared.get(), RC_("Undo", "Assign spot ink to gradient stop"), "");
    auto const inspect = [&](SpotInk::Ink const &expected) {
        shared->ensureUpToDate();
        auto stroke = getGradient(rect, FOR_STROKE);
        ASSERT_TRUE(stroke);
        auto const xml = sp_repr_save_buf(shared->getReprDoc());
        editor.setGradient(stroke);
        editor.selectStop(sp_last_stop(stroke->getVector()));
        EXPECT_TRUE(info->get_visible());
        EXPECT_EQ(info->get_text().raw(), ink_description(expected).raw());
        EXPECT_EQ(sp_repr_save_buf(shared->getReprDoc()), xml);
    };
    inspect(ink);
    ASSERT_TRUE(DocumentUndo::undo(shared.get()));
    inspect(other);
    ASSERT_TRUE(DocumentUndo::redo(shared.get()));
    inspect(ink);
    editor.setGradient(nullptr);
    EXPECT_FALSE(info->get_visible());
}

TEST_F(SpotInkTest, AssignPictureInkKeepsSamplesAndUndoesOnce)
{
    using Result = RetainedSamples::Assignment;
    SpotInk::Ink const black{"Shadow", Color(Type::CMYK, {0, 0, 0, 1})};
    SpotInk::Ink const lake{"Lake", Color(Type::CMYK, {1, .2, 0, 0}), .375};
    std::string png;
    auto node = picture(black, png, "href");
    ASSERT_TRUE(node);
    auto const tiff = samples_tiff(3, 1, "\0\x3f\xff"sv, 1, "\xff\x7f\0"sv);
    ASSERT_TRUE(tiff);
    RetainedSamples::keep(*node, *tiff, png);
    RetainedSamples::mark_calibrated_gray(*node);
    node->setAttribute("opacity", "0.75");
    node->setAttribute("id", "grey");
    std::string sibling_png;
    auto sibling = picture(black, sibling_png);
    ASSERT_TRUE(sibling);
    doc->ensureUpToDate();
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    std::string const samples = node->attribute("proof:samples");
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    ASSERT_EQ(RetainedSamples::assign_ink(*image, lake), Result::Changed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Assign spot ink to picture"), "");
    auto const check = [&](SPDocument &document) {
        document.ensureUpToDate();
        auto painted = cast<SPImage>(document.getObjectById("grey"));
        ASSERT_TRUE(painted);
        auto ink = Inkscape::UI::Widget::picture_ink(painted);
        ASSERT_TRUE(ink);
        EXPECT_EQ(ink->name, lake.name);
        EXPECT_DOUBLE_EQ(ink->tint, lake.tint);
        EXPECT_STREQ(painted->getAttribute("proof:samples"), samples.c_str());
        EXPECT_FALSE(painted->getAttribute("proof:calibrated-gray"));
        EXPECT_FALSE(painted->getAttribute("xlink:href"));
        EXPECT_STRNE(painted->getAttribute("href"), png_uri(png).c_str());
        EXPECT_STREQ(painted->getAttribute("opacity"), "0.75");
    };
    check(*doc);
    EXPECT_EQ(RetainedSamples::assign_ink(*image, lake), Result::Unchanged);
    EXPECT_STREQ(sibling->attribute("proof:ink"), "Shadow");
    EXPECT_STREQ(sibling->attribute("xlink:href"), png_uri(sibling_png).c_str());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(SpotInk::read(node));
    EXPECT_STREQ(node->attribute("href"), png_uri(png).c_str());
    EXPECT_TRUE(RetainedSamples::calibrated_gray(*node));
    EXPECT_FALSE(Ink::InkTable::build(*doc)->find(lake.name));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(SpotInkTest, OpaqueGray16TakesAPictureInkWithoutLosingLevels)
{
    using Result = RetainedSamples::Assignment;
    SpotInk::Ink const shadow{"Shadow", Color(Type::CMYK, {0, 0, 0, 1})};
    SpotInk::Ink const lake{"Lake", Color(Type::CMYK, {1, .15, 0, 0}), .99995};
    std::string png;
    auto node = picture(shadow, png);
    ASSERT_TRUE(node);
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    std::string const gray{"\0\x01\x7f\x01\xff\xfe", 6};
    auto const masked = device16_tiff(3, 1, gray, 1, 0, std::string("\xff\xff\x7f\x80\0\0", 6));
    ASSERT_TRUE(masked);
    RetainedSamples::keep(*node, *masked, png);
    doc->ensureUpToDate();
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    SpotInk::Ink const rgb{"RGB", Color(Type::RGB, {.4, .3, .7})};
    EXPECT_EQ(RetainedSamples::assign_ink(*image, rgb), Result::UnsupportedInk);
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    auto const masked_samples = std::string(node->attribute("proof:samples"));
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    ASSERT_EQ(RetainedSamples::assign_ink(*image, lake), Result::Changed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Assign spot ink to picture"), "");
    doc->ensureUpToDate();
    EXPECT_STREQ(node->attribute("proof:samples"), masked_samples.c_str());
    EXPECT_STREQ(node->attribute("proof:ink"), "Lake");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_STREQ(node->attribute("proof:samples"), masked_samples.c_str());
    EXPECT_FALSE(SpotInk::read(node));

    auto const opaque = device16_tiff(3, 1, gray, 1, 0);
    ASSERT_TRUE(opaque);
    RetainedSamples::keep(*node, *opaque, png);
    node->setAttribute("id", "gray16");
    doc->ensureUpToDate();
    auto const samples = std::string(node->attribute("proof:samples"));
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    ASSERT_EQ(RetainedSamples::assign_ink(*image, lake), Result::Changed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Assign spot ink to picture"), "");
    auto check = [&](SPDocument &document) {
        document.ensureUpToDate();
        auto painted = cast<SPImage>(document.getObjectById("gray16"));
        ASSERT_TRUE(painted);
        auto ink = Inkscape::UI::Widget::picture_ink(painted);
        ASSERT_TRUE(ink);
        EXPECT_EQ(ink->name, lake.name);
        EXPECT_DOUBLE_EQ(ink->tint, lake.tint);
        EXPECT_STREQ(painted->getAttribute("proof:samples"), samples.c_str());
    };
    check(*doc);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_FALSE(SpotInk::read(node));
    EXPECT_STREQ(node->attribute("proof:samples"), samples.c_str());
    EXPECT_STREQ(node->attribute("xlink:href"), png_uri(png).c_str());
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(SpotInkTest, AssignPictureInkRejectsInvalidInputBeforeEditing)
{
    using Result = RetainedSamples::Assignment;
    SpotInk::Ink const lake{"Lake", Color(Type::CMYK, {1, 0, 0, 0})};
    SpotInk::Ink const gold{"Gold", Color(Type::CMYK, {0, .25, 1, 0})};
    std::string png;
    auto node = picture(lake, png);
    ASSERT_TRUE(node);
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    ASSERT_TRUE(image);
    auto const refused = [&](SpotInk::Ink const &ink, Result expected) {
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        EXPECT_EQ(RetainedSamples::assign_ink(*image, ink), expected);
        EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    };
    refused({"All", gold.alternate}, Result::UnsupportedInk);
    refused({"Lake", gold.alternate, .1}, Result::Conflict);
    ASSERT_EQ(RetainedSamples::assign_ink(*image, gold), Result::Changed);
    doc->ensureUpToDate();
    EXPECT_STREQ(node->attribute("proof:ink"), "Gold");
    node->setAttribute("proof:samples-for", "stale");
    refused(lake, Result::InvalidSamples);
    auto const cmyk = samples_tiff(3, 1, std::string(12, '\0'), 4);
    ASSERT_TRUE(cmyk);
    node->setAttribute("xlink:href", png_uri(png));
    RetainedSamples::keep(*node, *cmyk, png);
    doc->ensureUpToDate();
    refused(lake, Result::InvalidSamples);
    RetainedSamples::drop(*node);
    refused(lake, Result::InvalidSamples);
    node->setAttribute("xlink:href", "linked.png");
    refused(lake, Result::Linked);
}

namespace {

/// Get GTK ready for widgets that no window shows. Returns why it can't be, or null.
char const *widgets_unavailable()
{
    if (g_strcmp0(g_getenv("INKSCAPE_TEST_GUI"), "1") != 0) return "GUI test: set INKSCAPE_TEST_GUI=1";
    if (!gtk_init_check()) return "GTK unavailable";
    Gtk::init_gtkmm_internals();
    UI::Widget::register_all();
    Extension::init();
    return nullptr;
}

/// Click the button and get the dialog it opened, if it did. Without a window that one isn't shown.
UI::Widget::InkTintDialog *open_tint(Gtk::Button &button)
{
    g_signal_emit_by_name(button.gobj(), "clicked");
    for (auto window : Gtk::Window::list_toplevels()) {
        auto dialog = dynamic_cast<UI::Widget::InkTintDialog *>(window);
        if (dialog && dialog->waiting()) return dialog;
    }
    return nullptr;
}

template <typename T>
T *part(Gtk::Widget &dialog, char const *name)
{
    return dynamic_cast<T *>(UI::find_widget_by_name(dialog, name, false));
}

} // namespace

TEST_F(SpotInkTest, SwatchEditorExplainsALockedPlateColour)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;
    doc = SPDocument::createNewDocFromMem(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
        <defs><proof:inks>
          <proof:ink name="Mismatch" alternate="#0000ff" role="Cut"/>
          <proof:ink name="Duplicate" alternate="#ff0000" role="White"/>
          <proof:ink name="Duplicate" alternate="#ff0000" role="White"/>
        </proof:inks></defs>
      </svg>)svg"sv);
    ASSERT_TRUE(doc);
    Color const red(Type::RGB, {1, 0, 0});
    auto mismatch = ink_swatch({"Mismatch", red, .5});
    auto duplicate = ink_swatch({"Duplicate", red});
    auto plain = ink_swatch({"Plain", red});
    auto record = sp_repr_lookup_descendant(doc->getReprRoot(), "name", "Mismatch");
    ASSERT_TRUE(mismatch && duplicate && plain && record);
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());

    SwatchEditor editor(Type::HSL, "/swatch-editor");
    unsigned changed = 0;
    editor.signal_color_changed().connect([&](SPGradient *, Color const &) { ++changed; });
    editor.set_document(doc.get());
    auto note = part<Gtk::Label>(editor, "SwatchPlateNote");
    auto name = part<Gtk::Label>(editor, "SwatchNameNote");
    auto spot = part<Gtk::CheckButton>(editor, "SwatchSpotInk");
    ASSERT_TRUE(note && name && spot);
    auto check = [&](bool locked) {
        EXPECT_EQ(note->get_visible(), locked);
        EXPECT_EQ(note->get_text().empty(), !locked);
        EXPECT_EQ(editor.get_picker().get_sensitive(), !locked);
        EXPECT_FALSE(name->get_visible());
        EXPECT_TRUE(spot->get_active());
        EXPECT_TRUE(spot->is_sensitive());
    };
    editor.select_vector(duplicate);
    check(true);
    editor.select_vector(plain);
    check(false);
    editor.select_vector(mismatch);
    check(true);

    // Only the separate record changes. The swatch keeps the same name and colour.
    record->setAttribute("alternate", "#ff0000");
    DocumentUndo::done(doc.get(), RC_("Undo", "Correct plate colour"), "");
    editor.select_vector(mismatch);
    check(false);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(true);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(false);
    EXPECT_EQ(changed, 0u);
    editor.get_picker().set_color(Color(Type::RGB, {0, 1, 0}));
    EXPECT_EQ(changed, 1u);
    editor.select_vector(duplicate);
    editor.set_document(nullptr);
    EXPECT_FALSE(note->get_visible());
    EXPECT_TRUE(editor.get_picker().get_sensitive());
}

TEST_F(SpotInkTest, SwatchEditorExplainsANameItRefuses)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;

    SpotInk::Ink const blue{"Blue", Color(Type::CMYK, {1, .5, 0, 0})};
    auto const mine = ink_swatch(blue);
    auto const twin = ink_swatch({"Red", blue.alternate});
    ASSERT_TRUE(mine && twin && ink_swatch({"Foil", Color(Type::CMYK, {0, 0, 0, .5})}));
    auto const process = sp_document_default_gradient_vector(doc.get(), Color(Type::CMYK, {0, 0, 0, 1}), 1, true);
    ASSERT_TRUE(process);
    process->setSwatch();
    process->setLabel("Black");

    SwatchEditor editor(Type::HSL, "/swatch-editor");
    // What the panels do with a label.
    editor.signal_label_changed().connect([](SPGradient *swatch, Glib::ustring const &label) {
        sp_rename_swatch(swatch, label);
    });
    editor.set_document(doc.get());
    editor.select_vector(mine);
    auto const note = part<Gtk::Label>(editor, "SwatchNameNote");
    auto const join = part<Gtk::Button>(editor, "SwatchJoinInks");
    auto const spot = part<Gtk::CheckButton>(editor, "SwatchSpotInk");
    ASSERT_TRUE(note && join && spot);
    Gtk::Entry *entry = nullptr; // In the grid that also has the box with the note.
    for (auto child = note->get_parent()->get_parent()->get_first_child(); child; child = child->get_next_sibling()) {
        if (auto found = dynamic_cast<Gtk::Entry *>(child)) entry = found;
    }
    ASSERT_TRUE(entry);
    EXPECT_EQ(entry->get_text().raw(), "Blue");
    auto leave = [&] {
        bool found = false;
        auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(entry->gobj()));
        for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            auto controller = g_list_model_get_item(controllers, i);
            if (GTK_IS_EVENT_CONTROLLER_FOCUS(controller) &&
                g_strcmp0(gtk_event_controller_get_name(GTK_EVENT_CONTROLLER(controller)), "SwatchNameFocus") == 0) {
                g_signal_emit_by_name(controller, "leave");
                found = true;
            }
            g_object_unref(controller);
        }
        g_object_unref(controllers);
        EXPECT_TRUE(found);
    };
    auto const check = [&](char const *ink, bool noted, bool can_join) {
        EXPECT_STREQ(mine->getAttribute("proof:ink"), ink);
        EXPECT_EQ(note->get_visible(), noted);
        EXPECT_EQ(note->get_text().empty(), !noted);
        EXPECT_EQ(join->get_visible(), can_join);
        EXPECT_EQ(entry->has_css_class("error"), noted);
        // The note says what the ink is called while the field shows something else.
        if (noted) EXPECT_NE(note->get_text().raw().find(ink), std::string::npos);
    };
    check("Blue", false, false);
    entry->set_text("");
    EXPECT_TRUE(entry->get_text().empty());
    leave();
    EXPECT_EQ(entry->get_text().raw(), "Blue");
    entry->select_region(0, -1);
    entry->set_text("Red");
    check("Blue", true, true);
    EXPECT_EQ(entry->get_text().raw(), "Red") << "typing goes on from here";
    entry->set_text("Reddish");
    check("Reddish", false, false);
    for (auto name : {"Foil", "Black", "None", "All", " "}) {
        SCOPED_TRACE(name);
        entry->set_text(name);
        check("Reddish", true, false);
    }
    // Another swatch comes with its own name, and without the note.
    editor.select_vector(twin);
    EXPECT_FALSE(note->get_visible());
    EXPECT_EQ(entry->get_text().raw(), "Red");
    EXPECT_STREQ(twin->getAttribute("proof:ink"), "Red");
    editor.select_vector(mine);
    EXPECT_EQ(entry->get_text().raw(), "Reddish");
    DocumentUndo::done(doc.get(), RC_("Undo", "Rename swatch"), "");

    entry->set_text("Red");
    check("Reddish", true, true);
    // Undo of another edit does not discard the pending name.
    doc->getReprRoot()->setAttribute("width", "101");
    DocumentUndo::done(doc.get(), RC_("Undo", "Resize page"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(entry->get_text().raw(), "Red");
    check("Reddish", true, true);
    leave();
    EXPECT_EQ(entry->get_text().raw(), "Reddish");
    EXPECT_TRUE(join->get_visible());
    g_signal_emit_by_name(join->gobj(), "clicked");
    check("Red", false, false);
    EXPECT_EQ(entry->get_text().raw(), "Red");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(entry->get_text().raw(), "Reddish");
    EXPECT_STREQ(mine->getAttribute("proof:ink"), "Reddish");
    EXPECT_STREQ(twin->getAttribute("proof:ink"), "Red");
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_EQ(entry->get_text().raw(), "Red");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(entry->get_text().raw(), "Reddish");

    // The switch goes back off, until the swatch has a name for its plate.
    editor.select_vector(process);
    spot->set_active(true);
    EXPECT_FALSE(spot->get_active());
    EXPECT_FALSE(SpotInk::read(process->getRepr()));
    EXPECT_TRUE(note->get_visible());
    EXPECT_FALSE(join->get_visible());
    entry->set_text("Key plate");
    EXPECT_FALSE(note->get_visible());
    EXPECT_STREQ(process->getAttribute("inkscape:label"), "Key plate");
    spot->set_active(true);
    EXPECT_TRUE(spot->get_active());
    EXPECT_STREQ(process->getAttribute("proof:ink"), "Key plate");
}

TEST_F(SpotInkTest, TintDialogSyncsSliderAndNumber)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;

    Color const red(Type::RGB, {1, 0, 0});
    for (auto name : {"All", "None", "[Registration]"}) {
        EXPECT_FALSE(can_choose_tint(SpotInk::Ink{name, red}, false)) << name;
        EXPECT_FALSE(can_choose_tint(SpotInk::Ink{name, red}, true)) << name;
    }
    for (auto name : {"Cyan", "Magenta", "Yellow", "Black"}) {
        EXPECT_FALSE(can_choose_tint(SpotInk::Ink{name, red}, true)) << name;
    }
    EXPECT_FALSE(can_choose_tint({}, true));
    EXPECT_TRUE(can_choose_tint(SpotInk::Ink{"Foil", red}, true));
    EXPECT_TRUE(can_choose_tint(SpotInk::Ink{"Foil", red}, false));

    EXPECT_EQ(InkTintDialog::percent_text(0), "0");
    EXPECT_EQ(InkTintDialog::percent_text(100), "100");
    EXPECT_EQ(InkTintDialog::percent_text(37.5).size(), 4u);

    // A swatch of the ink stands in for what a panel shows. A third has more digits than the number.
    SpotInk::Ink const foil{"Blue & <Foil>", Color(Type::CMYK, {1, 0, 0, 0}), 1. / 3};
    auto swatch = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), foil)));
    ASSERT_TRUE(swatch);
    InkInspector label;
    label.set_source(swatch->getFirstStop());
    if (!label.ink()) {
        // The swatch itself carries the ink. Give its stop the same.
        auto node = swatch->getFirstStop()->getRepr();
        SpotInk::write(node, foil);
        auto const colour = SpotInk::display_color(foil.alternate, foil.tint).toString(false);
        node->setAttribute("style", "stop-color:" + colour);
        label.set_source(label.source());
    }
    ASSERT_TRUE(label.ink());
    auto const was = *label.ink();
    auto const original = sp_repr_save_buf(doc->getReprDoc());

    int assigned = 0;
    std::optional<SpotInk::Ink> last;
    Glib::ustring refusal;
    auto const open = [&] {
        return std::make_unique<InkTintDialog>(label, "Only this one changes.", [&](SpotInk::Ink const &chosen) {
            ++assigned;
            last = chosen;
            return refusal;
        });
    };

    auto dialog = open();
    auto value = part<Gtk::Entry>(*dialog, "InkTintValue");
    auto slider = part<Gtk::Scale>(*dialog, "InkTintSlider");
    auto apply = part<Gtk::Button>(*dialog, "InkTintApply");
    auto message = part<Gtk::Label>(*dialog, "InkTintMessage");
    ASSERT_TRUE(value && slider && apply && message);
    EXPECT_EQ(value->get_text().raw(), InkTintDialog::percent_text(was.tint * 100));
    EXPECT_NEAR(slider->get_value(), was.tint * 100, 1e-9);
    EXPECT_TRUE(apply->get_sensitive());

    slider->set_value(80);
    EXPECT_EQ(value->get_text().raw(), "80");
    value->set_text("62 %");
    EXPECT_DOUBLE_EQ(slider->get_value(), 62);
    EXPECT_EQ(value->get_text().raw(), "62 %");
    EXPECT_TRUE(message->get_text().empty());
    auto const reject = [&](char const *text) {
        auto const before = slider->get_value();
        value->set_text(text);
        EXPECT_FALSE(apply->get_sensitive()) << text;
        EXPECT_FALSE(message->get_text().empty()) << text;
        EXPECT_DOUBLE_EQ(slider->get_value(), before) << text;
        dialog->response(Gtk::ResponseType::APPLY);
        EXPECT_TRUE(dialog->waiting()) << text;
    };
    // Each corrects a refused number.
    auto const accept = [&](char const *text, double percent) {
        reject("-1");
        value->set_text(text);
        EXPECT_TRUE(apply->get_sensitive()) << text;
        EXPECT_TRUE(message->get_text().empty()) << text;
        EXPECT_DOUBLE_EQ(slider->get_value(), percent) << text;
        EXPECT_EQ(value->get_text().raw(), text);
    };
    for (auto text : {"", "ink", "-1", "101", "5x", "nan", "inf", "99.99999", "0.00001%", "1e-8", "1e1", "0x10",
                      ".", "+", "%", "+-5", "- 0", "6 2", "62%%", "62.5.5", "-0.0001", "100.0001",
                      "0.00000000000000000001", "-0.00000000000000000001",
                      // A double takes these for 100 or 62.5.
                      "99.9999999999999999%", "100.00000000000000001", "62.50000000000000001",
                      // These could wrap around to 100 or 0.
                      "4294967396", "18446744073709551616", "0.18446744073709551616"}) {
        reject(text);
    }
    std::pair<char const *, double> const numbers[]{
        {"0", 0}, {"-0", 0}, {"-0.0 %", 0}, {"0.0001", .0001}, {".5", .5}, {"5.", 5}, {"37.1234", 37.1234},
        {"+62.5", 62.5}, {"  62.5  % ", 62.5}, {"0000000000062.5", 62.5}, {"62.5000000000000000000000", 62.5},
        {"99.9999", 99.9999}, {"100", 100}, {"100.000000%", 100}};
    for (auto const &[text, percent] : numbers) accept(text, percent);
    std::string const locale = std::setlocale(LC_NUMERIC, nullptr);
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") || std::setlocale(LC_NUMERIC, "German")) {
        accept("62,5", 62.5);
        accept("62.5", 62.5);
        accept(",0001", .0001);
        reject("99,9999999999999999");
        reject("6.2,5");
    }
    std::setlocale(LC_NUMERIC, locale.c_str());
    value->set_text("0");
    EXPECT_TRUE(apply->get_sensitive());
    EXPECT_EQ(assigned, 0);
    dialog->response(Gtk::ResponseType::CANCEL);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(assigned, 0);

    // Untouched, the number stands for the exact tint. The assignment then finds nothing to change.
    dialog = open();
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(assigned, 1);
    ASSERT_TRUE(last);
    EXPECT_EQ(last->tint, was.tint);

    dialog = open();
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("62");
    dialog->response(Gtk::ResponseType::APPLY);
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(assigned, 2);
    EXPECT_EQ(last->name, foil.name);
    EXPECT_DOUBLE_EQ(last->tint, .62);
    EXPECT_FALSE(dialog->waiting());

    // The tint is the very number typed. Untouched, it isn't the 100 that this one shows.
    SpotInk::Ink const nearly{foil.name, foil.alternate, .9999999999};
    auto const apply_text = [&](char const *text) {
        last.reset();
        InkTintDialog typed(nearly, "", [&](SpotInk::Ink const &chosen) {
            last = chosen;
            return Glib::ustring{};
        });
        auto entry = part<Gtk::Entry>(typed, "InkTintValue");
        EXPECT_EQ(entry->get_text().raw(), "100");
        if (text) entry->set_text(text);
        typed.response(Gtk::ResponseType::APPLY);
        return last ? last->tint : -1;
    };
    EXPECT_EQ(apply_text(nullptr), nearly.tint);
    EXPECT_EQ(apply_text("99.9999"), .999999);
    EXPECT_EQ(apply_text("37.1234"), .371234);
    EXPECT_EQ(apply_text("0.0001%"), .000001);
    EXPECT_EQ(apply_text("100.00000"), 1);
    EXPECT_EQ(apply_text("-0"), 0);
    EXPECT_FALSE(std::signbit(apply_text("-0")));

    // A refusal stays to be read, and can't be tried again on something that may have changed.
    refusal = "It can't.";
    dialog = open();
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(assigned, 3);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(part<Gtk::Label>(*dialog, "InkTintMessage")->get_text().raw(), refusal.raw());
    EXPECT_FALSE(part<Gtk::Button>(*dialog, "InkTintApply")->get_sensitive());
    EXPECT_TRUE(part<Gtk::Button>(*dialog, "InkTintCancel")->get_sensitive());

    // Showing the same ink again is no change. Showing something else is.
    dialog = open();
    label.set_source(label.source());
    EXPECT_TRUE(dialog->waiting());
    label.set_source(nullptr);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(part<Gtk::Label>(*dialog, "InkTintMessage")->get_text().raw(), InkTintDialog::changed().raw());
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(assigned, 3);
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
}

TEST_F(SpotInkTest, TintDialogClosesPaintPopoverBeforePresenting)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;

    SpotInk::Ink const ink{"Copper", Color(Type::RGB, {1, 0, 0})};
    auto swatch = cast<SPGradient>(doc->getObjectById(SpotInk::ensure(doc.get(), ink)));
    ASSERT_TRUE(swatch && swatch->getFirstStop());
    auto stop = swatch->getFirstStop();
    SpotInk::write(stop->getRepr(), ink);
    stop->setAttribute("style", "stop-color:#ff0000");
    auto const original = sp_repr_save_buf(doc->getReprDoc());

    Gtk::Window window;
    Gtk::MenuButton launcher;
    Gtk::Popover popover;
    Gtk::Box content(Gtk::Orientation::VERTICAL);
    InkInspector label;
    label.set_source(stop);
    ASSERT_TRUE(label.ink());
    auto button = make_tint_button("Tint");
    button->set_visible();
    content.append(label);
    content.append(*button);
    popover.set_child(content);
    launcher.set_popover(popover);
    window.set_child(launcher);
    window.set_default_size(260, 120);
    auto detach = scope_exit([&] {
        popover.popdown();
        launcher.unset_popover();
        popover.unset_child();
        window.unset_child();
    });
    auto const pump = [] {
        for (int i = 0; i < 500 && g_main_context_pending(nullptr); ++i) g_main_context_iteration(nullptr, false);
    };
    int assigned = 0;
    std::unique_ptr<InkTintDialog> dialog;
    sigc::scoped_connection clicked = button->signal_clicked().connect([&] {
        dialog = std::make_unique<InkTintDialog>(label, "One stop.", [&](SpotInk::Ink const &chosen) {
            ++assigned;
            EXPECT_DOUBLE_EQ(chosen.tint, .37);
            return Glib::ustring{};
        });
        dialog->signal_map().connect([&] { EXPECT_FALSE(popover.get_visible()); });
        dialog->show_over(*button);
    });
    window.present();
    pump();
    for (auto response : {Gtk::ResponseType::CANCEL, Gtk::ResponseType::APPLY}) {
        launcher.popup();
        pump();
        ASSERT_TRUE(button->get_mapped());
        ASSERT_TRUE(open_tint(*button));
        pump(); // Closing the paint popover must leave the dialog's own assignment live.
        EXPECT_FALSE(popover.get_visible());
        ASSERT_TRUE(dialog->get_visible() && dialog->waiting());
        EXPECT_EQ(dialog->get_transient_for(), &window);
        auto entry = part<Gtk::Entry>(*dialog, "InkTintValue");
        ASSERT_TRUE(entry);
        auto focus = dialog->get_focus();
        EXPECT_TRUE(focus && (focus == entry || focus->is_ancestor(*entry)));
        entry->set_text("37");
        EXPECT_EQ(assigned, 0);
        dialog->response(response);
        pump();
        EXPECT_FALSE(dialog->get_visible() || dialog->waiting());
        EXPECT_EQ(assigned, response == Gtk::ResponseType::APPLY ? 1 : 0);
        EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    }
}

TEST_F(SpotInkTest, PictureTintKeepsSamplesAndUndoesOnce)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;
    // ImageProperties subscribes to the theme. The headless fixture has none.
    struct TestTheme {
        Inkscape::UI::ThemeContext context;
        Inkscape::UI::ThemeContext *previous = INKSCAPE.themecontext;
        TestTheme() { INKSCAPE.themecontext = &context; }
        ~TestTheme() { INKSCAPE.themecontext = previous; }
    } theme;

    SpotInk::Ink const lake{"Lake", Color(Type::CMYK, {1, .2, 0, 0}), .375};
    std::string png, sibling_png, linked_png;
    auto node = picture(lake, png);
    auto sibling = picture(lake, sibling_png);
    auto linked = picture(lake, linked_png);
    ASSERT_TRUE(node && sibling && linked);
    node->setAttribute("opacity", "0.75");
    doc->ensureUpToDate();
    auto image = cast<SPImage>(doc->getObjectByRepr(node));
    auto sibling_image = cast<SPImage>(doc->getObjectByRepr(sibling));
    auto linked_image = cast<SPImage>(doc->getObjectByRepr(linked));
    ASSERT_TRUE(image && sibling_image && linked_image);
    DocumentUndo::done(doc.get(), RC_("Undo", "Import"), "");
    DocumentUndo::clearUndo(doc.get());

    ImageProperties panel;
    auto readout = dynamic_cast<InkInspector *>(panel.get_main().get_child_at(2, 1));
    auto button = dynamic_cast<Gtk::Button *>(panel.get_main().get_child_at(2, 2));
    ASSERT_TRUE(readout && button);
    EXPECT_FALSE(button->get_visible());
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    panel.update(image);
    EXPECT_TRUE(button->get_visible());

    auto dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Scale>(*dialog, "InkTintSlider")->set_value(10);
    dialog->response(Gtk::ResponseType::CANCEL);
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    EXPECT_EQ(part<Gtk::Entry>(*dialog, "InkTintValue")->get_text().raw(), InkTintDialog::percent_text(37.5));
    dialog->response(Gtk::ResponseType::APPLY); // The tint it already has.
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));

    std::string const samples = node->attribute("proof:samples");
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("62");
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    dialog->response(Gtk::ResponseType::APPLY);
    auto const check = [&](double tint) {
        doc->ensureUpToDate();
        panel.update(image);
        auto const ink = picture_ink(image);
        ASSERT_TRUE(ink);
        EXPECT_EQ(ink->name, lake.name);
        EXPECT_DOUBLE_EQ(ink->tint, tint);
        EXPECT_EQ(readout->get_text().raw(), ink_description(*ink).raw());
        EXPECT_TRUE(button->get_visible());
        EXPECT_EQ(png_uri(png) == node->attribute("xlink:href"), tint == lake.tint);
        EXPECT_STREQ(node->attribute("proof:samples"), samples.c_str());
        EXPECT_STREQ(node->attribute("opacity"), "0.75");
        auto const other = picture_ink(sibling_image);
        ASSERT_TRUE(other);
        EXPECT_DOUBLE_EQ(other->tint, lake.tint);
        EXPECT_STREQ(sibling->attribute("xlink:href"), png_uri(sibling_png).c_str());
    };
    check(.62);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(lake.tint);
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(.62);
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("62.0002");
    dialog->response(Gtk::ResponseType::APPLY);
    check(.620002);
    // These adjacent four-place percentages differ by slightly less
    // than 1e-6 when represented as fractions in binary.
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("62.0003");
    dialog->response(Gtk::ResponseType::APPLY);
    check(.620003);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(.620002);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(.62);

    // The preview no longer belongs to the samples by the time Apply is chosen.
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("20");
    node->setAttribute("proof:samples-for", "stale");
    auto const stale = sp_repr_save_buf(doc->getReprDoc());
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(part<Gtk::Label>(*dialog, "InkTintMessage")->get_text().raw(), InkTintDialog::changed().raw());
    EXPECT_EQ(stale, sp_repr_save_buf(doc->getReprDoc()));

    // A picture that was relinked, before the canvas or the label took it up.
    panel.update(linked_image);
    EXPECT_TRUE(button->get_visible());
    linked->setAttribute("xlink:href", "linked.png");
    EXPECT_FALSE(open_tint(*button));
    EXPECT_FALSE(button->get_visible());

    // Selecting another picture, and deleting the one that is shown.
    panel.update(sibling_image);
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    panel.update(nullptr);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_FALSE(button->get_visible());
    panel.update(sibling_image);
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    sibling_image->deleteObject();
    EXPECT_FALSE(dialog->waiting());
    EXPECT_FALSE(open_tint(*button));
    panel.update(nullptr);
}

TEST_F(SpotInkTest, PictureTintReleasesReparentedPanelTarget)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;
    UI::ThemeContext theme;
    auto previous = INKSCAPE.themecontext;
    auto restore = scope_exit([&] { INKSCAPE.themecontext = previous; });
    INKSCAPE.themecontext = &theme;

    SpotInk::Ink const ink{"Lake", Color(Type::CMYK, {1, .2, 0, 0}), .375};
    std::string png;
    auto first = picture(ink, png);
    auto second = picture(ink, png);
    ASSERT_TRUE(first && second);
    auto image = cast<SPImage>(doc->getObjectByRepr(first));
    auto other = cast<SPImage>(doc->getObjectByRepr(second));
    ASSERT_TRUE(image && other);

    // Object Attributes moves the controls out of ImageProperties. The grid outlives the panel.
    InkPropertyGrid grid;
    auto panel = std::make_unique<ImageProperties>();
    auto &source = panel->get_main();
    auto summary = source.get_child_at(2, 0);
    auto link = source.get_child_at(2, 3);
    ASSERT_TRUE(summary && link);
    auto info = dynamic_cast<Gtk::Label *>(summary->get_last_child());
    auto url = dynamic_cast<TextEntry *>(link->get_first_child());
    auto dpi = dynamic_cast<InkSpinButton *>(source.get_child_at(3, 6));
    auto button = dynamic_cast<Gtk::Button *>(source.get_child_at(2, 2));
    ASSERT_TRUE(info && url && dpi && button);
    reparent_properties(source, grid, true, false);
    ASSERT_TRUE(button->is_ancestor(grid) && url->is_ancestor(grid) && dpi->is_ancestor(grid));
    panel->update(image);
    ASSERT_NE(info->get_text().raw(), "-");
    auto dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("20");

    // A hidden panel may receive the selection change much later than release.
    image->deleteObject();
    ASSERT_EQ(info->get_text().raw(), "-");
    EXPECT_FALSE(button->get_visible());
    EXPECT_FALSE(dialog->waiting());
    auto const after = sp_repr_save_buf(doc->getReprDoc());
    theme.getChangeThemeSignal().emit();
    url->signal_commit().emit();
    dpi->signal_value_changed().emit(300.);
    EXPECT_FALSE(open_tint(*button));
    panel->update(other);
    EXPECT_TRUE(button->get_visible());
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_EQ(after, sp_repr_save_buf(doc->getReprDoc()));

    panel.reset();
    url->signal_commit().emit();
    dpi->signal_value_changed().emit(150.);
    EXPECT_FALSE(open_tint(*button));
    EXPECT_EQ(after, sp_repr_save_buf(doc->getReprDoc()));
}

TEST_F(SpotInkTest, UnmovedStopKeepsSharedGradient)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/options/forkgradientvectors/value", true);

    doc = SPDocument::createNewDocFromMem(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:proof="urn:x-proof:document:1">
          <defs>
            <linearGradient id="ramp">
              <stop offset="0" stop-color="#fff"/>
              <stop offset="100%" stop-color="#f00" proof:ink="Copper" proof:ink-alternate="#ff0000"/>
            </linearGradient>
            <linearGradient id="one" xlink:href="#ramp"/>
            <linearGradient id="two" xlink:href="#ramp"/>
          </defs>
          <rect width="20" height="10" fill="url(#one)"/>
          <rect y="10" width="20" height="10" fill="url(#two)"/>
        </svg>)svg"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto one = cast<SPGradient>(doc->getObjectById("one"));
    auto two = cast<SPGradient>(doc->getObjectById("two"));
    ASSERT_TRUE(one && two);
    auto ramp = one->getVector();
    ASSERT_TRUE(ramp && ramp == two->getVector() && ramp->hrefcount > 1);
    auto stop = sp_last_stop(ramp);
    ASSERT_TRUE(stop && stop_ink(stop));
    GradientEditor editor("/gradient-editor", Type::HSL, true, false);
    auto strip = part<GradientWithStops>(editor, "GradientEdit");
    ASSERT_TRUE(strip);
    editor.setGradient(one);
    DocumentUndo::done(doc.get(), RC_("Undo", "Open"), "");
    DocumentUndo::clearUndo(doc.get());
    auto const original = sp_repr_save_buf(doc->getReprDoc());

    // A vertical pointer motion or a drag against the end sends the original offset.
    strip->set_focused_stop(1);
    strip->signal_stop_offset_changed().emit(1, 1.);
    EXPECT_EQ(one->getVector(), ramp);
    EXPECT_EQ(two->getVector(), ramp);
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    ASSERT_FALSE(DocumentUndo::undo(doc.get()));

    // The first real movement must still split the shared ramp.
    strip->signal_stop_offset_changed().emit(1, .75);
    EXPECT_NE(one->getVector(), ramp);
    ASSERT_TRUE(sp_last_stop(one->getVector()));
    EXPECT_DOUBLE_EQ(sp_last_stop(one->getVector())->offset, .75);
    EXPECT_EQ(two->getVector(), ramp);
    EXPECT_DOUBLE_EQ(stop->offset, 1.);
    editor.setGradient(nullptr);
}

TEST_F(SpotInkTest, StopTintChangesOnlyTheShownPaint)
{
    using namespace Inkscape::UI::Widget;
    if (auto why = widgets_unavailable()) GTEST_SKIP() << why;

    // Two objects share both of their paints, and both paints share their stops.
    constexpr auto svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:proof="urn:x-proof:document:1">
          <defs><linearGradient id="ramp">
            <stop id="left" offset="0" stop-color="#ffffff"/>
            <stop id="right" offset="1" stop-color="#ff0000" stop-opacity=".25"
                  proof:ink="Copper" proof:ink-alternate="#ff0000"/>
          </linearGradient>
          <radialGradient id="stroke" xlink:href="#ramp"/></defs>
          <rect id="one" width="20" height="10" fill="url(#ramp)" stroke="url(#stroke)"/>
          <rect id="two" width="20" height="10" fill="url(#ramp)" stroke="url(#stroke)"/>
        </svg>)svg"sv;
    auto shared = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(shared);
    shared->ensureUpToDate();
    auto one = cast<SPItem>(shared->getObjectById("one"));
    auto two = cast<SPItem>(shared->getObjectById("two"));
    ASSERT_TRUE(one && two);
    auto const paint = getGradient(one, FOR_STROKE);
    ASSERT_TRUE(paint);

    SPDesktop desktop(shared->getNamedView());
    INKSCAPE.add_desktop(&desktop);
    auto unregister = scope_exit([&] { INKSCAPE.remove_desktop(&desktop); });
    desktop.getSelection()->set(one);
    GradientEditor editor("/gradient-editor", Type::HSL, true, false);
    InkInspector *info = nullptr;
    for (auto widget = editor.getColorBox().get_first_child(); widget; widget = widget->get_next_sibling()) {
        if (auto child = dynamic_cast<InkInspector *>(widget)) info = child;
    }
    ASSERT_TRUE(info);
    auto button = dynamic_cast<Gtk::Button *>(info->get_next_sibling());
    ASSERT_TRUE(button);
    ASSERT_EQ(button->get_name().raw(), "InkTintButton");
    auto const show_last = [&] {
        shared->ensureUpToDate();
        auto stroke = getGradient(one, FOR_STROKE);
        ASSERT_TRUE(stroke);
        editor.setGradient(stroke);
        editor.selectStop(sp_last_stop(stroke->getVector()));
    };
    show_last();
    EXPECT_TRUE(info->get_visible());
    EXPECT_FALSE(button->get_visible()); // There is no desktop to change it in.
    editor.set_ink_target(&desktop, FOR_STROKE);
    EXPECT_TRUE(button->get_visible());
    editor.selectStop(paint->getVector()->getFirstStop());
    EXPECT_FALSE(button->get_visible()); // This stop is in no ink.
    show_last();
    EXPECT_TRUE(button->get_visible());
    DocumentUndo::done(shared.get(), RC_("Undo", "Open"), "");
    DocumentUndo::clearUndo(shared.get());

    auto const original = sp_repr_save_buf(shared->getReprDoc());
    auto dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Scale>(*dialog, "InkTintSlider")->set_value(10);
    dialog->response(Gtk::ResponseType::CANCEL);
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    dialog->response(Gtk::ResponseType::APPLY); // The tint it already has.
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(original, sp_repr_save_buf(shared->getReprDoc()));
    EXPECT_FALSE(DocumentUndo::undo(shared.get()));

    // Another object selected with it, although it has the very same stop.
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    desktop.getSelection()->add(two);
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(part<Gtk::Label>(*dialog, "InkTintMessage")->get_text().raw(), InkTintDialog::changed().raw());
    desktop.getSelection()->set(one);

    // Another paint shown, and another ink in the stop before its label took that up.
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    editor.set_ink_target(&desktop, FOR_FILL);
    EXPECT_FALSE(dialog->waiting());
    editor.set_ink_target(&desktop, FOR_STROKE);
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("42");
    auto stop = sp_last_stop(paint->getVector())->getRepr();
    stop->setAttribute("proof:ink", "Silver");
    auto const renamed = sp_repr_save_buf(shared->getReprDoc());
    dialog->response(Gtk::ResponseType::APPLY);
    EXPECT_FALSE(dialog->waiting());
    EXPECT_EQ(renamed, sp_repr_save_buf(shared->getReprDoc()));
    stop->setAttribute("proof:ink", "Copper");
    show_last();
    EXPECT_EQ(original, sp_repr_save_buf(shared->getReprDoc()));
    DocumentUndo::done(shared.get(), RC_("Undo", "Rename"), "");
    DocumentUndo::clearUndo(shared.get());

    // Enter on the stop opens it too: with Tab the strip always ends on its last stop.
    auto strip = UI::find_widget_by_name(editor, "GradientEdit", false);
    ASSERT_TRUE(strip);
    gboolean handled = FALSE;
    auto controllers = gtk_widget_observe_controllers(strip->gobj());
    for (guint i = 0; !handled && i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_KEY(controller)) {
            g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_Return, 0u, 0u, &handled);
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    EXPECT_TRUE(handled);

    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("42");
    EXPECT_EQ(original, sp_repr_save_buf(shared->getReprDoc()));
    dialog->response(Gtk::ResponseType::APPLY);
    auto const check = [&](double tint) {
        show_last();
        auto const last = [](SPItem *item, PaintTarget target) {
            return sp_last_stop(getGradient(item, target)->getVector());
        };
        auto const ink = stop_ink(last(one, FOR_STROKE));
        ASSERT_TRUE(ink);
        EXPECT_EQ(ink->name, "Copper");
        EXPECT_NEAR(ink->tint, tint, 1e-9);
        EXPECT_NEAR(last(one, FOR_STROKE)->getColor().getOpacity(), .25, 1e-5);
        EXPECT_EQ(info->get_text().raw(), ink_description(*ink).raw());
        EXPECT_TRUE(button->get_visible());
        EXPECT_EQ(getGradient(one, FOR_STROKE) == paint, tint == 1);
        EXPECT_EQ(getGradient(two, FOR_STROKE), paint);
        for (auto kept : {last(one, FOR_FILL), last(two, FOR_FILL), last(two, FOR_STROKE)}) {
            auto const other = stop_ink(kept);
            ASSERT_TRUE(other);
            EXPECT_EQ(other->tint, 1);
        }
        // The next swatch still goes where it would have gone without the button.
        EXPECT_FALSE(editor.ink_paint());
    };
    check(.42);
    ASSERT_TRUE(DocumentUndo::undo(shared.get()));
    check(1);
    EXPECT_FALSE(DocumentUndo::undo(shared.get()));
    ASSERT_TRUE(DocumentUndo::redo(shared.get()));
    check(.42);
    // A stop's own tint must survive the tolerance used to group palette entries.
    dialog = open_tint(*button);
    ASSERT_TRUE(dialog);
    part<Gtk::Entry>(*dialog, "InkTintValue")->set_text("99.9999");
    dialog->response(Gtk::ResponseType::APPLY);
    check(.999999);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(shared->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    reopened->ensureUpToDate();
    auto const saved = getGradient(cast<SPItem>(reopened->getObjectById("one")), FOR_STROKE);
    ASSERT_TRUE(saved && saved->getVector());
    auto const kept = stop_ink(sp_last_stop(saved->getVector()));
    ASSERT_TRUE(kept);
    EXPECT_DOUBLE_EQ(kept->tint, .999999);
    ASSERT_TRUE(DocumentUndo::undo(shared.get()));
    check(.42);
    editor.setGradient(nullptr);
    EXPECT_FALSE(button->get_visible());
    editor.set_ink_target(nullptr, FOR_STROKE);
}
