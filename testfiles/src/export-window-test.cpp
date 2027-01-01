// SPDX-License-Identifier: GPL-2.0-or-later
#include "config.h"
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <system_error>
#include <gtest/gtest.h>
#include <glibmm/fileutils.h>
#include <glibmm/convert.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include "colors/color.h"
#include "document.h"
#include "extension/db.h"
#include "extension/internal/cairo-ps-out.h"
#include "extension/internal/png-output.h"
#include "extension/internal/svg.h"
#include "extension/output.h"
#include "inkscape.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/sp-use.h"
#include "page-manager.h"
#include "ui/dialog/export-file.h"
#include "ui/dialog/export-window/state.h"
#include "util/preview.h"
#include "util/scope_exit.h"
#include "util/units.h"
#include "xml/repr.h"
#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER)
#include <GlobalParams.h>
#include <PDFDoc.h>
#include "extension/internal/pdfinput/placed-page.h"
#include "extension/internal/pdfinput/poppler-transition-api.h"
#include "extension/internal/pdfoutput/pdf-output.h"
#endif

namespace {
using namespace Inkscape;
using namespace Inkscape::UI::Dialog::ExportPlanning;
using namespace std::literals;

constexpr auto single_clone = R"svg(
  <rect id="source" x="5" y="5" width="25" height="25" fill="red"/>
  <use id="copy" href="#source" x="50"/>
)svg";

// The 100 x 50 test page, sampled inside the rectangles at y=15. PDF
// previews are transparent where the SVG preview has a white background.
std::uint32_t placement_rgb(cairo_surface_t *surface, int x)
{
    cairo_surface_flush(surface);
    auto const col = x * cairo_image_surface_get_width(surface) / 100;
    auto const row = 15 * cairo_image_surface_get_height(surface) / 50;
    auto const data = cairo_image_surface_get_data(surface) + row * cairo_image_surface_get_stride(surface);
    std::uint32_t pixel;
    std::memcpy(&pixel, data + col * sizeof(pixel), sizeof(pixel));
    return (pixel & 0xffffff) + (255 - (pixel >> 24)) * 0x010101;
}

class ExportWindow : public ::testing::Test {
protected:
    static void SetUpTestSuite()
    {
        Application::create(false);
        if (!Extension::db.get(SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE)) Extension::Internal::Svg::init();
        if (!Extension::db.get(SP_MODULE_KEY_RASTER_PNG)) Extension::Internal::PngOutput::init();
    }

    std::unique_ptr<SPDocument> doc;
    std::string folder;
    Row png{{".png", ""}, {}};
    Row svg{{".svg", "", 96, false}, {}};
    Row pdf{{".pdf", "", 96, false}, {}};

    void SetUp() override
    {
        auto dir = g_dir_make_tmp("proof-export-XXXXXX", nullptr);
        ASSERT_TRUE(dir);
        folder = Glib::filename_to_utf8(dir);
        g_free(dir);
        doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
     width="100pt" height="60pt" viewBox="0 0 100 60">
  <defs>
    <view id="front" viewBox="0 0 100 60"/>
    <view id="back" viewBox="120 10 70 80"/>
    <view id="detail" viewBox="-60 100 40 30"/>
  </defs>
  <g inkscape:groupmode="layer" transform="translate(3,1)" id="art">
    <rect id="a" x="7" y="4" width="25" height="30"/>
    <rect id="b" x="127" y="19" width="35" height="15"/>
    <rect id="c" x="-53" y="109" width="15" height="10"/>
  </g>
  <g inkscape:groupmode="layer" id="extra"><rect id="d" x="135" y="25" width="5" height="5"/></g>
</svg>)svg"sv);
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        ASSERT_EQ(doc->getPageManager().getPageCount(), 3);
    }

    static Geom::Rect area(double x, double y, double w, double h)
    {
        return Geom::Rect::from_xywh(x, y, w, h) * Geom::Scale(96. / 72);
    }

    void check(Item const &item, std::string const &expected)
    {
        for (auto key : {SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE, SP_MODULE_KEY_OUTPUT_SVG}) {
            SCOPED_TRACE(item.label + " " + key);
            auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(key));
            ASSERT_TRUE(ext);
            auto path = Glib::build_filename(folder, item.label + key + ".svg");
            PlannedFile out{{item, 0, path, false}, ".svg", {}, 1};
            auto result = write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
            ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
            auto file = SPDocument::createNewDocFromMem(Glib::file_get_contents(Glib::filename_from_utf8(path)));
            ASSERT_TRUE(file);
            file->ensureUpToDate();
            auto box = file->getViewBox();
            EXPECT_NEAR(box.left(), 0, .001);
            EXPECT_NEAR(box.top(), 0, .001);
            EXPECT_NEAR(box.width(), item.area.width() * .75, .001);
            EXPECT_NEAR(box.height(), item.area.height() * .75, .001);
            EXPECT_NEAR(file->getWidth().value("px"), item.area.width(), .001);
            EXPECT_NEAR(file->getHeight().value("px"), item.area.height(), .001);
            auto &pages = file->getPageManager();
            EXPECT_LE(pages.getPageCount(), 1); // No explicit view means a single root page.
            if (auto page = pages.getFirstPage()) {
                EXPECT_NEAR(page->getDocumentRect().left(), 0, .001);
                EXPECT_NEAR(page->getDocumentRect().top(), 0, .001);
                EXPECT_NEAR(page->getDocumentRect().width(), item.area.width(), .001);
                EXPECT_NEAR(page->getDocumentRect().height(), item.area.height(), .001);
            }
            for (auto id : {"a", "b", "c", "d"}) {
                SCOPED_TRACE(id);
                auto obj = cast<SPItem>(file->getObjectById(id));
                EXPECT_EQ(bool(obj), expected.find(id) != std::string::npos);
                if (!obj) continue;
                auto before = cast<SPItem>(doc->getObjectById(id))->documentVisualBounds();
                auto after = obj->documentVisualBounds();
                ASSERT_TRUE(before && after);
                EXPECT_NEAR(after->left(), before->left() - item.area.left(), .001);
                EXPECT_NEAR(after->top(), before->top() - item.area.top(), .001);
                EXPECT_NEAR(after->width(), before->width(), .001);
                EXPECT_NEAR(after->height(), before->height(), .001);
            }
            EXPECT_EQ(doc->getPageManager().getPageCount(), 3);
        }
    }

    Input boards() const
    {
        Input input;
        input.mode = Mode::Pages;
        for (auto page : doc->getPageManager().getPages()) {
            input.pages.push_back({page->getId(), page->getId(), page->getDocumentRect(), {}});
        }
        return input;
    }

    void load_placements(std::string const &body)
    {
        doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
            "width='100' height='50' viewBox='0 0 100 50'>" + body + "</svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
    }

    void check_placements(std::string const &label, std::vector<std::string> const &ids,
                          std::initializer_list<std::pair<int, std::uint32_t>> samples)
    {
        SCOPED_TRACE(label);
        auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
        Item const item{label, Geom::Rect(0, 0, 100, 50), ids, {}, {}};
        auto const check_pixels = [&](SPDocument &copy) {
            copy.ensureUpToDate();
            auto drawing = std::make_shared<Drawing>();
            auto const key = SPItem::display_key_new(1);
            drawing->setRoot(copy.getRoot()->invoke_show(*drawing, key, SP_ITEM_SHOW_DISPLAY));
            auto hide = scope_exit([&] { copy.getRoot()->invoke_hide(key); });
            auto image = UI::Preview::render_preview(&copy, drawing, 0xffffffff, nullptr, 100, 50, item.area);
            ASSERT_TRUE(image);
            for (auto const &[x, rgb] : samples) {
                EXPECT_EQ(placement_rgb(image->cobj(), x), rgb) << "x=" << x;
            }
        };
        // Both PDF and SVG receive this copy. Check actual paint, since an
        // unselected source can still be needed by a selected placement.
        auto copy = vector_copy(*doc, item);
        ASSERT_TRUE(copy);
        check_pixels(*copy);
        for (auto key : {SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE, SP_MODULE_KEY_OUTPUT_SVG}) {
            SCOPED_TRACE(key);
            auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(key));
            ASSERT_TRUE(ext);
            auto path = Glib::build_filename(folder, label + key + ".svg");
            PlannedFile out{{item, 0, path, false}, ".svg", {}, 1};
            auto result = write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
            ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
            auto reopened = SPDocument::createNewDocFromMem(Glib::file_get_contents(Glib::filename_from_utf8(path)));
            ASSERT_TRUE(reopened);
            check_pixels(*reopened);
        }
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    }
};

TEST_F(ExportWindow, CloneSelectionOnlyOrBoth)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(single_clone));
    check_placements("only", {"copy"}, {{15, 0xffffff}, {65, 0xff0000}});
    check_placements("both", {"source", "copy"}, {{15, 0xff0000}, {65, 0xff0000}});
}

TEST_F(ExportWindow, CloneSelectionChain)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <rect id="source" fill="red" x="5" y="5" width="18" height="20"/>
      <use id="middle" href="#source" x="25"/>
      <use id="end" xlink:href="#middle" x="35"/>)svg"));
    check_placements("chain", {"end"}, {{14, 0xffffff}, {38, 0xffffff}, {72, 0xff0000}});
    check_placements("pair", {"middle", "end"}, {{14, 0xffffff}, {38, 0xff0000}, {72, 0xff0000}});
    auto copy = vector_copy(*doc, Item{"chain", Geom::Rect(0, 0, 100, 50), {"end"}, {}, {}});
    auto end = cast<SPUse>(copy->getObjectById("end"));
    auto middle = cast<SPUse>(copy->getObjectById("middle"));
    ASSERT_TRUE(end && middle);
    EXPECT_EQ(end->get_original(), middle);
    ASSERT_TRUE(middle->get_original());
    EXPECT_EQ(middle->get_original(), copy->getObjectById("source"));
}

TEST_F(ExportWindow, CloneSelectionSharedTransformedSource)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <g fill="red">
        <rect id="source" transform="translate(5 5) scale(2 1)" width="10" height="20"/>
      </g>
      <g id="placements" transform="translate(5 0)" fill="blue">
        <use id="first" href="#source" x="25"/>
        <use id="second" xlink:href="#source" x="60" fill="lime"/>
      </g>)svg"));
    // The placements inherit their own colours. Both retain the source's 2x width.
    check_placements("shared", {"placements"},
                     {{15, 0xffffff}, {33, 0xffffff}, {36, 0x0000ff}, {53, 0x0000ff}, {60, 0xffffff},
                      {71, 0x00ff00}, {89, 0x00ff00}, {92, 0xffffff}});
}

TEST_F(ExportWindow, CloneSelectionChildAndWholeGroupUse)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <g id="source" transform="translate(5 5)" fill="red">
        <rect id="child" width="15" height="20"/>
        <rect id="sibling" x="20" width="15" height="20" fill="blue"/>
      </g>
      <use id="copy" href="#source" x="50"/>)svg"));
    // The sibling is only visible in the complete copy of the group.
    check_placements("partial", {"child", "copy"},
                     {{12, 0xff0000}, {32, 0xffffff}, {62, 0xff0000}, {82, 0x0000ff}});
}

TEST_F(ExportWindow, CloneSelectionStylesheet)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <style>#sibling {fill:blue} #unselected {fill:lime}</style>
      <g id="source" transform="translate(5 5)">
        <rect id="child" width="10" height="20"/>
        <rect id="sibling" x="15" width="10" height="20"/>
        <rect id="unselected" x="30" width="10" height="20" style="fill:red"/>
      </g>
      <use id="copy" href="#source" x="50" fill="lime"/>)svg"));
    // Direct stylesheet rules, inline priority and the placement's own
    // inherited colour must all survive a new definition with new IDs.
    check_placements("styled", {"child", "copy"},
                     {{10, 0x000000}, {25, 0xffffff}, {40, 0xffffff},
                      {60, 0x00ff00}, {75, 0x0000ff}, {90, 0xff0000}});
}

TEST_F(ExportWindow, CloneSelectionClippedUse)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <defs><clipPath id="clip"><use href="#window"/></clipPath></defs>
      <rect id="window" x="25" y="5" width="8" height="20"/>
      <g id="source" fill="red">
        <rect id="child" x="5" y="5" width="15" height="20"/>
        <rect id="sibling" x="25" y="5" width="20" height="20" fill="blue" clip-path="url(#clip)"/>
      </g>
      <use id="copy" href="#source" x="50"/>)svg"));
    check_placements("clipped", {"child", "copy"},
                     {{12, 0xff0000}, {29, 0xffffff}, {62, 0xff0000}, {79, 0x0000ff}, {89, 0xffffff}});
}

TEST_F(ExportWindow, CloneSelectionPatternUse)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <defs>
        <pattern id="base" patternUnits="userSpaceOnUse" width="25" height="25">
          <use id="tile" href="#motif" fill="blue"/>
        </pattern>
        <pattern id="alias" xlink:href="#base"/>
      </defs>
      <g fill="red"><rect id="motif" x="4" y="4" width="14" height="18"/></g>
      <g fill="url(#alias)"><rect id="paint" x="50" width="50" height="25"/></g>)svg"));
    // A child inherits a pattern whose tile comes from a second pattern.
    // The tile uses its own colour. The source only draws when selected.
    check_placements("pattern", {"paint"}, {{10, 0xffffff}, {60, 0x0000ff}, {71, 0xffffff}, {85, 0x0000ff}});
    check_placements("pattern-both", {"motif", "paint"}, {{10, 0xff0000}, {60, 0x0000ff}, {85, 0x0000ff}});
    auto copy = vector_copy(*doc, Item{"pattern", Geom::Rect(0, 0, 100, 50), {"paint"}, {}, {}});
    auto tile = cast<SPUse>(copy->getObjectById("tile"));
    ASSERT_TRUE(tile && tile->get_original());
    EXPECT_EQ(tile->get_original(), copy->getObjectById("motif"));
}

TEST_F(ExportWindow, CloneSelectionStrokePatternUse)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <style>#right {fill:blue}</style>
      <defs><pattern id="tile" patternUnits="userSpaceOnUse" width="40" height="25">
        <use xlink:href="#motif" fill="lime"/>
      </pattern></defs>
      <g id="motif">
        <rect id="left" x="4" y="4" width="10" height="19"/>
        <rect id="right" x="19" y="4" width="12" height="19"/>
      </g>
      <path id="line" d="M40,15 H90" fill="none" stroke="url(#tile)" stroke-width="16"/>)svg"));
    // The tile needs the whole group, including the stylesheet colour
    // of the child whose original placement was excluded.
    check_placements("stroke-tile", {"left", "line"},
                     {{8, 0x000000}, {24, 0xffffff}, {48, 0x00ff00}, {64, 0x0000ff}, {76, 0xffffff}});
}

TEST_F(ExportWindow, CloneSelectionMarkerUse)
{
    ASSERT_NO_FATAL_FAILURE(load_placements(R"svg(
      <style>#stamp {fill:lime}</style>
      <defs><marker id="tip" markerUnits="userSpaceOnUse" refX="0" refY="15" markerWidth="25"
                    markerHeight="30" viewBox="0 0 25 30" orient="0">
        <use href="#stamp"/>
      </marker></defs>
      <rect id="stamp" x="5" y="6" width="14" height="18"/>
      <path id="line" d="M35,15 H65" stroke="black" stroke-width="4" fill="none" marker-end="url(#tip)"/>)svg"));
    check_placements("marker", {"line"}, {{10, 0xffffff}, {50, 0x000000}, {75, 0x00ff00}, {90, 0xffffff}});
}

TEST_F(ExportWindow, CloneSelectionNestedPartialGroups)
{
    std::string const sources = R"svg(
      <g id="inner">
        <rect id="blue" x="14" y="5" width="8" height="20" fill="blue"/>
        <rect id="green" x="29" y="5" width="8" height="20" fill="lime"/>
      </g>
      <g id="outer">
        <rect id="red" x="4" y="5" width="8" height="20" fill="red"/>
        <use href="#inner" x="10"/>
      </g>)svg";
    std::string const placement = R"svg(<use id="copy" href="#outer" x="50"/>)svg";
    for (bool first : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(load_placements(first ? placement + sources : sources + placement));
        // The left side shows only the two selected children. The entire outer
        // placement on the right includes both colours of the nested group.
        check_placements(first ? "copy-first" : "copy-last", {"red", "blue", "copy"},
                         {{8, 0xff0000}, {18, 0x0000ff}, {28, 0xffffff}, {34, 0xffffff}, {43, 0xffffff},
                          {58, 0xff0000}, {78, 0x0000ff}, {93, 0x00ff00}});
    }
}

#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
TEST_F(ExportWindow, CloneSelectionPdf)
{
    if (!Extension::Internal::PdfOutput::supports_pdf17()) GTEST_SKIP();
    if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(ext);
    ext->set_gui(false);
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    ASSERT_NO_FATAL_FAILURE(load_placements(single_clone));
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    Item const item{"only", Geom::Rect(0, 0, 100, 50), {"copy"}, {}, {}};
    auto path = Glib::build_filename(folder, "only.pdf");
    PlannedFile out{{item, 0, path, false}, ".pdf", {}, 1, true};
    auto result = write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
    ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
    auto image = Extension::Internal::placed_page_surface(Glib::file_get_contents(Glib::filename_from_utf8(path)));
    ASSERT_TRUE(image);
    auto cleanup = scope_exit([&] { cairo_surface_destroy(image); });
    EXPECT_EQ(placement_rgb(image, 15), 0xffffffu);
    EXPECT_NE(placement_rgb(image, 65), 0xffffffu);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
}
#endif

TEST_F(ExportWindow, Artboards)
{
    check({"front", area(0, 0, 100, 60), {}, {"front"}, {}}, "a");
    check({"back", area(120, 10, 70, 80), {}, {"back"}, {}}, "bd");
    check({"detail", area(-60, 100, 40, 30), {}, {"detail"}, {}}, "c");
}

TEST_F(ExportWindow, ArtboardPaintDependencies)
{
    // Only the second board prints. Its pattern clones a top-level shape,
    // its marker a child of a layer. Both originals are on the first board.
    doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
     xmlns:xlink="http://www.w3.org/1999/xlink" width="100" height="50" viewBox="-10 -8 100 50">
  <defs>
    <view id="omit" viewBox="-10 -8 100 50"/>
    <view id="keep" viewBox="150 -40 100 50"/>
    <pattern id="tile" patternUnits="userSpaceOnUse" width="25" height="25">
      <use id="tile-copy" xlink:href="#motif"/>
    </pattern>
    <pattern id="alias" xlink:href="#tile"/>
    <marker id="tip" markerUnits="userSpaceOnUse" refY="15" markerWidth="25" markerHeight="30"
            viewBox="0 0 25 30" orient="0"><use id="tip-copy" xlink:href="#stamp"/></marker>
  </defs>
  <rect id="motif" x="4" y="5" width="14" height="18" fill="red"/>
  <g inkscape:groupmode="layer">
    <rect id="stamp" x="4" y="5" width="14" height="18" fill="lime"/>
    <rect id="unused" x="30" width="25" height="25"/>
  </g>
  <g inkscape:groupmode="layer" transform="translate(150 -40)">
    <rect width="50" height="25" fill="url(#alias)"/>
    <path d="M50 15H65" stroke="black" stroke-width="4" fill="none" marker-end="url(#tip)"/>
  </g>
</svg>)svg"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    Item const item{"keep", Geom::Rect(150, -40, 250, 10), {}, {"keep"}, {}};
    auto const pixels = [](cairo_surface_t *image) {
        EXPECT_EQ(placement_rgb(image, 10), 0xff0000u);
        EXPECT_EQ(placement_rgb(image, 21), 0xffffffu);
        EXPECT_EQ(placement_rgb(image, 35), 0xff0000u);
        EXPECT_EQ(placement_rgb(image, 58), 0x000000u);
        EXPECT_EQ(placement_rgb(image, 75), 0x00ff00u);
    };
    std::vector<char const *> writers{SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE, SP_MODULE_KEY_OUTPUT_SVG};
#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
    if (Extension::Internal::PdfOutput::supports_pdf17()) {
        if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
        if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
        writers.push_back("org.inkscape.output.pdf.capypdf");
    }
#endif
    for (auto key : writers) {
        SCOPED_TRACE(key);
        auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(key));
        ASSERT_TRUE(ext);
        auto const gui = ext->get_gui();
        auto restore = scope_exit([&] { ext->set_gui(gui); });
        ext->set_gui(false);
        auto const suffix = key == "org.inkscape.output.pdf.capypdf"sv ? ".pdf" : ".svg";
        auto path = Glib::build_filename(folder, std::string(key) + suffix);
        PlannedFile out{{item, 0, path, false}, suffix, {}, 1, false};
        auto result = write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
        ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
        auto data = Glib::file_get_contents(Glib::filename_from_utf8(path));
#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
        if (suffix == ".pdf"sv) {
            auto image = Extension::Internal::placed_page_surface(data);
            ASSERT_TRUE(image);
            auto cleanup = scope_exit([&] { cairo_surface_destroy(image); });
            pixels(image);
            continue;
        }
#endif
        auto file = SPDocument::createNewDocFromMem(data);
        ASSERT_TRUE(file);
        file->ensureUpToDate();
        EXPECT_FALSE(file->getObjectById("unused"));
        for (auto id : {"tile-copy", "tip-copy"}) {
            auto use = cast<SPUse>(file->getObjectById(id));
            EXPECT_TRUE(use && use->get_original()) << id;
        }
        auto drawing = std::make_shared<Drawing>();
        auto const display = SPItem::display_key_new(1);
        drawing->setRoot(file->getRoot()->invoke_show(*drawing, display, SP_ITEM_SHOW_DISPLAY));
        auto hide = scope_exit([&] { file->getRoot()->invoke_hide(display); });
        auto image = UI::Preview::render_preview(file.get(), drawing, 0xffffffff, nullptr,
                                                 100, 50, Geom::Rect(0, 0, 100, 50));
        ASSERT_TRUE(image);
        pixels(image->cobj());
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
}

TEST_F(ExportWindow, ShiftedViewport)
{
    doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" width="100pt" height="60pt" viewBox="300 150 100 60">
  <defs>
    <view id="front" viewBox="300 150 100 60"/>
    <view id="back" viewBox="420 160 70 80"/>
    <view id="detail" viewBox="240 250 40 30"/>
  </defs>
  <rect id="a" x="310" y="155" width="25" height="30"/>
  <rect id="b" x="430" y="170" width="35" height="15"/>
</svg>)svg"sv);
    doc->ensureUpToDate();
    auto p = plan_files(boards(), {svg}, one_x_dpi(*doc), folder, "art");
    ASSERT_EQ(p.outputs.size(), 3u);
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE));
    ASSERT_TRUE(ext);
    auto result = write_file(*doc, p.outputs[1], *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
    ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
    auto copy = SPDocument::createNewDocFromMem(Glib::file_get_contents(
        Glib::filename_from_utf8(p.outputs[1].file.filename)));
    ASSERT_TRUE(copy);
    copy->ensureUpToDate();
    auto b = cast<SPItem>(copy->getObjectById("b"));
    ASSERT_TRUE(b);
    auto box = b->documentVisualBounds();
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->left(), 10 * 96. / 72, .001);
    EXPECT_NEAR(box->top(), 10 * 96. / 72, .001);
    EXPECT_NEAR(copy->getWidth().value("px"), 70 * 96. / 72, .001);
    EXPECT_FALSE(copy->getObjectById("a"));
    p = plan_files(boards(), {png}, 72, folder, "art");
    ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_RASTER_PNG));
    ASSERT_TRUE(ext);
    result = write_file(*doc, p.outputs[1], *ext, Colors::Color(0xffffffff), Extension::MissingLinkAction::RequirePresent, false);
    ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
    auto img = gdk_pixbuf_new_from_file(Glib::filename_from_utf8(p.outputs[1].file.filename).c_str(), nullptr);
    ASSERT_TRUE(img);
    auto rgb = gdk_pixbuf_get_pixels(img);
    EXPECT_EQ(rgb[0], 255);
    EXPECT_EQ(rgb[12 * gdk_pixbuf_get_rowstride(img) + 12 * gdk_pixbuf_get_n_channels(img)], 0);
    g_object_unref(img);
}

#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER)
TEST_F(ExportWindow, CombinedAndSeparatePdf)
{
    if (!Extension::Internal::PdfOutput::supports_pdf17()) GTEST_SKIP();
    if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(ext);
    ext->set_gui(false);
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    auto split = pdf;
    split.format.one_pdf = false;
    auto in = boards();
    in.pages.erase(in.pages.begin());
    auto p = plan_files(in, {pdf, split}, 72, folder, "art");
    ASSERT_EQ(p.outputs.size(), 3u);
    for (auto const &file : p.outputs) {
        auto r = write_file(*doc, file, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
        ASSERT_EQ(r.outcome, Outcome::Written) << r.reason;
        auto path = Glib::filename_from_utf8(file.file.filename);
        auto saved = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
        ASSERT_TRUE(saved && saved->isOk());
        ASSERT_EQ(saved->getNumPages(), int(file.pages));
        for (int i = 0; i < saved->getNumPages(); ++i) {
            bool second = file.file.item.pages[i] == "back";
            EXPECT_NEAR(saved->getPageMediaWidth(i + 1), second ? 70 : 40, .01);
            EXPECT_NEAR(saved->getPageMediaHeight(i + 1), second ? 80 : 30, .01);
        }
    }
}

TEST_F(ExportWindow, OpenPdfRequiresOneCompletedStandaloneFile)
{
    if (!Extension::Internal::PdfOutput::supports_pdf17()) GTEST_SKIP();
    auto const writer = "org.inkscape.output.pdf.capypdf";
    if (!Extension::db.get(writer)) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(writer));
    ASSERT_TRUE(ext);
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    auto const options = read_options(*ext);
    auto const gui = ext->get_gui();
    auto restore = scope_exit([&] { apply_options(*ext, options); ext->set_gui(gui); });
    ext->set_gui(false);
    apply_options(*ext, {{"textToPath", "embed"}});

    // Three artboards are still one file. Only inspect eligibility, never
    // activate the button or launch a system viewer in this test.
    ExportRun run(plan_files(boards(), {pdf}, 72, folder, "Print copy"));
    ASSERT_EQ(run.plan.outputs.size(), 1u);
    ASSERT_EQ(run.plan.outputs[0].pages, 3u);
    auto const path = Glib::filename_from_utf8(run.plan.outputs[0].file.filename);
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());
    run.next([&](PlannedFile const &out, ExportRun::Progress const &poll) {
        return write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false, poll);
    }, {});
    auto &result = run.results.front();
    ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
    EXPECT_EQ(run.viewable_pdf(writer, "embed"), path);
    result.report.add("item", "warning", Extension::Severity::Warning);
    EXPECT_EQ(run.viewable_pdf(writer, "paths"), path);
    EXPECT_TRUE(run.viewable_pdf(writer, "LaTeX").empty());
    EXPECT_TRUE(run.viewable_pdf(writer, "").empty());
    EXPECT_TRUE(run.viewable_pdf("org.inkscape.output.ai.native", "embed").empty());
    EXPECT_TRUE(run.viewable_pdf("other.pdf", "embed").empty());

    // Leave the valid file in place to distinguish the run checks from
    // a test that merely recognises a PDF on disk.
    auto const written = result;
    result.report.error("item", "error");
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());
    result = written;
    result.report.written = false;
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());
    result = written;
    result.outcome = Outcome::Cancelled;
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());
    result.outcome = Outcome::Failed;
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());
    run.retry();
    result = written;
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());
    run.next([&](auto const &, auto const &) { return written; }, {});
    EXPECT_EQ(run.viewable_pdf(writer, "embed"), path);
    run.cancel();
    EXPECT_TRUE(run.viewable_pdf(writer, "embed").empty());

    ExportRun batch(plan_files(boards(), {pdf, svg}, 72, folder, "Print copy"));
    ASSERT_GT(batch.plan.outputs.size(), 1u);
    EXPECT_EQ(batch.plan.outputs.front().file.filename, run.plan.outputs[0].file.filename);
    while (batch.active()) {
        batch.next([&](auto const &, auto const &) {
            return batch.position == 0 ? written : Result{Outcome::Failed, "failure", {}};
        }, {});
    }
    EXPECT_TRUE(batch.viewable_pdf(writer, "embed").empty());
    ExportRun single(run.plan);
    single.next([&](auto const &, auto const &) { return written; }, {});
    auto &file = single.plan.outputs.front();
    file.extension = ".ai";
    EXPECT_TRUE(single.viewable_pdf(writer, "embed").empty());
    file.extension = ".pdf";
    EXPECT_EQ(single.viewable_pdf(writer, "embed"), path);
    Glib::file_set_contents(path, "replaced");
    EXPECT_TRUE(single.viewable_pdf(writer, "embed").empty());
}

TEST_F(ExportWindow, SelectedPdfPageBleed)
{
    if (!Extension::Internal::PdfOutput::supports_pdf17()) GTEST_SKIP();
    if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(ext);
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    auto const options = read_options(*ext);
    auto const gui = ext->get_gui();
    auto restore = scope_exit([&] { apply_options(*ext, options); ext->set_gui(gui); });
    ext->set_gui(false);
    ASSERT_TRUE(options.contains("usePageBleed"));

    doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
     width="192" height="96" viewBox="0 0 192 96">
  <defs>
    <view id="front" viewBox="0 0 192 96"/>
    <view id="back" viewBox="240 16 80 64" inkscape:bleed="4 8 12 16"/>
    <view id="detail" viewBox="-160 120 128 64" inkscape:bleed="8 4 4 8"/>
  </defs>
  <rect id="edge" x="228" y="28" width="8" height="6" fill="#f40"/>
  <rect x="248" y="26" width="24" height="24"/>
  <rect x="-146" y="140" width="18" height="18"/>
</svg>)svg"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto snapshot = doc->copy();
    snapshot->ensureUpToDate();
    auto check = [&](char const *name, unsigned count, bool combined, bool bleed) {
        SCOPED_TRACE(name);
        auto in = boards();
        ASSERT_EQ(in.pages.size(), 3u);
        in.pages.erase(in.pages.begin());
        in.pages.resize(count);
        pdf.format.one_pdf = combined;
        auto plan = plan_files(in, {pdf}, 96, folder, name);
        ASSERT_EQ(plan.outputs.size(), 1u);
        auto const &file = plan.outputs.front();
        ASSERT_EQ(file.pages, count);
        if (count == 1 && bleed) {
            auto prepared = vector_copy(*snapshot, file.file.item);
            ASSERT_EQ(prepared->getPageManager().getPageCount(), 1);
            EXPECT_TRUE(prepared->getObjectById("edge")); // Wholly within the left bleed.
        }
        apply_options(*ext, {{"usePageBleed", bleed ? "true" : "false"}});
        ASSERT_EQ(ext->get_param_bool("usePageBleed"), bleed);
        auto result = write_file(*snapshot, file, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
        ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
        EXPECT_EQ(result.report.findings.size(), bleed ? 0u : count) << result.report.details(true);
        EXPECT_FALSE(result.report.has_errors());
        auto path = Glib::filename_from_utf8(file.file.filename);
        auto saved = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
        ASSERT_TRUE(saved && saved->isOk());
        ASSERT_EQ(saved->getNumPages(), int(count));
        for (unsigned i = 0; i < count; ++i) {
            auto page = saved->getPage(i + 1);
            ASSERT_TRUE(page);
            // Page boxes are in points, measured from the lower left.
            double const width = i ? 96 : 60;
            double const left = bleed ? (i ? 6 : 12) : 0;
            double const bottom = bleed ? (i ? 3 : 9) : 0;
            double const media_width = width + (bleed ? (i ? 9 : 18) : 0);
            double const media_height = 48 + (bleed ? (i ? 9 : 12) : 0);
            EXPECT_NEAR(page->getMediaWidth(), media_width, .01);
            EXPECT_NEAR(page->getMediaHeight(), media_height, .01);
            auto const &box = page->getBleedBox();
            EXPECT_NEAR(box.x1, 0, .01);
            EXPECT_NEAR(box.y1, 0, .01);
            EXPECT_NEAR(box.x2, media_width, .01);
            EXPECT_NEAR(box.y2, media_height, .01);
            auto const &trim = page->getTrimBox();
            EXPECT_NEAR(trim.x1, left, .01);
            EXPECT_NEAR(trim.y1, bottom, .01);
            EXPECT_NEAR(trim.x2, left + width, .01);
            EXPECT_NEAR(trim.y2, bottom + 48, .01);
        }
    };
    check("combined", 2, true, true);
    check("single", 1, true, true);
    check("trim", 1, true, false);
    check("trim-combined", 2, true, false);
    check("separate", 1, false, true);
}

#ifdef HAVE_POPPLER_CAIRO
TEST_F(ExportWindow, CustomPdfPageBleed)
{
    if (!Extension::Internal::PdfOutput::supports_pdf17()) GTEST_SKIP();
    if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(ext);
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    auto const options = read_options(*ext);
    auto const gui = ext->get_gui();
    auto restore = scope_exit([&] { apply_options(*ext, options); ext->set_gui(gui); });
    ext->set_gui(false);
    // Trim is 72 x 36 pt. The custom sheet is 100 x 50 pt. Both coloured
    // rectangles are entirely outside even the saved two-pixel bleed.
    apply_options(*ext, {{"usePageBleed", "false"}, {"bleedTop", "6"}, {"bleedRight", "10"},
                         {"bleedBottom", "8"}, {"bleedLeft", "18"}});
    doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
     width="96" height="48" viewBox="0 0 96 48">
  <defs>
    <view id="front" viewBox="0 0 96 48"/>
    <view id="back" viewBox="160 32 96 48" inkscape:bleed="2"/>
    <view id="detail" viewBox="-176 100 96 48" inkscape:bleed="2"/>
  </defs>
  <g inkscape:groupmode="layer" id="inks">
    <rect id="left" x="142" y="40" width="10" height="8" fill="#f40"/>
    <rect id="right" x="-76" y="108" width="6" height="8" fill="#06c"/>
    <rect x="196" y="40" width="16" height="8"/>
    <rect x="-140" y="108" width="16" height="8"/>
  </g>
</svg>)svg"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const before = sp_repr_save_buf(doc->getReprDoc()).raw();
    auto check = [&](char const *name, unsigned count, bool selected) {
        SCOPED_TRACE(name);
        auto in = boards();
        ASSERT_EQ(in.pages.size(), 3u);
        in.pages.erase(in.pages.begin());
        in.pages.resize(count);
        in.hide = selected;
        for (auto id : {"left", "right"}) {
            auto item = cast<SPItem>(doc->getObjectById(id));
            ASSERT_TRUE(item && item->documentVisualBounds());
            in.selection.push_back({id, id, *item->documentVisualBounds(), {}});
        }
        auto plan = plan_files(in, {pdf}, 96, folder, name);
        ASSERT_EQ(plan.outputs.size(), 1u);
        auto const &file = plan.outputs.front();
        ASSERT_EQ(file.pages, count);
        auto result = write_file(*doc, file, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
        ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
        auto data = Glib::file_get_contents(Glib::filename_from_utf8(file.file.filename));
        for (unsigned i = 0; i < count; ++i) {
            SCOPED_TRACE(i);
            auto image = Extension::Internal::placed_page_surface(data, i + 1);
            ASSERT_TRUE(image);
            auto cleanup = scope_exit([&] { cairo_surface_destroy(image); });
            EXPECT_NE(placement_rgb(image, i ? 95 : 8), 0xffffffu);
            EXPECT_EQ(placement_rgb(image, i ? 8 : 95), 0xffffffu);
            EXPECT_EQ(placement_rgb(image, 50) == 0xffffffu, selected);
        }
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw(), before);
    };
    check("single", 1, false);
    check("selected", 1, true);
    check("combined", 2, false);
    check("selected-combined", 2, true);
}
#endif

TEST_F(ExportWindow, LegacyPdfRowsKeepTheirPrintDefaults)
{
    constexpr auto id = "org.inkscape.output.pdf.capypdf";
    if (!Extension::db.get(id)) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(id));
    ASSERT_TRUE(ext);
    auto const original = read_options(*ext);
    auto const gui = ext->get_gui();
    auto restore = scope_exit([&] { apply_options(*ext, original); ext->set_gui(gui); });
    ext->set_gui(false);

    // The first PDF rows had five options. Trim marks arrived before their adjustable sizes.
    Options const first{{"PDFversion", "PDF-2.0"}, {"textToPath", "embed"}, {"strokesToPath", "false"},
                        {"blurToBitmap", "true"}, {"resolution", "300"}};
    auto trim = first;
    trim.emplace("usePageBleed", "false");
    trim.emplace("trimMarks", "true");
    apply_options(*ext, {{"usePageBleed", "false"}, {"trimMarks", "true"}, {"trimMarkOffset", "12.5"},
                         {"trimMarkWeight", "0.5"}, {"registrationMarks", "true"}, {"preserveHyperlinks", "false"}});
    if (original.contains("downsampleRgb")) ext->set_param_optiongroup("downsampleRgb", "150");
    auto const recent = read_options(*ext);
    auto const rows = decode_rows(encode_rows({{pdf, id, first}, {pdf, id, trim}, {pdf, id, recent},
                                               {pdf, id, {}}, {svg, SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE, first}}));
    ASSERT_EQ(rows.size(), 5u);
    EXPECT_TRUE(rows[3].options.empty());
    EXPECT_EQ(rows[4].options, first);
    for (auto i : {0, 1, 2}) {
        SCOPED_TRACE(i);
        apply_options(*ext, rows[i].options);
        EXPECT_EQ(ext->get_param_bool("usePageBleed"), i == 0);
        EXPECT_EQ(ext->get_param_bool("trimMarks"), i != 0);
        EXPECT_DOUBLE_EQ(ext->get_param_float("trimMarkOffset"), i == 2 ? 12.5 : 6);
        EXPECT_DOUBLE_EQ(ext->get_param_float("trimMarkWeight"), i == 2 ? 0.5 : 0.25);
        EXPECT_EQ(ext->get_param_bool("registrationMarks"), i == 2);
        EXPECT_EQ(ext->get_param_bool("preserveHyperlinks"), i != 2);
        if (original.contains("downsampleRgb")) {
            EXPECT_STREQ(ext->get_param_optiongroup("downsampleRgb"), i == 2 ? "150" : "off");
        }
    }
}

TEST_F(ExportWindow, TrimMarksOnlyOnArtboards)
{
    if (!Extension::Internal::PdfOutput::supports_pdf17()) GTEST_SKIP();
    if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(ext);
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    auto const options = read_options(*ext);
    auto const gui = ext->get_gui();
    auto restore = scope_exit([&] { apply_options(*ext, options); ext->set_gui(gui); });
    ASSERT_TRUE(options.contains("trimMarks"));
    ASSERT_TRUE(options.contains("registrationMarks"));
    ASSERT_TRUE(options.contains("preserveHyperlinks"));
    ASSERT_TRUE(options.contains("trimMarkWeight"));
    ASSERT_TRUE(options.contains("trimMarkOffset"));
    ext->set_gui(false);
    ext->set_param_bool("trimMarks", true);
    ext->set_param_bool("registrationMarks", true);
    ext->set_param_bool("preserveHyperlinks", false);
    ext->set_param_float("trimMarkWeight", 0.65);
    ext->set_param_float("trimMarkOffset", 9.75);
    auto rows = decode_rows(encode_rows({{pdf, "with marks", read_options(*ext)}}));
    ASSERT_EQ(rows.size(), 1u);
    apply_options(*ext, options);
    ext->set_param_bool("preserveHyperlinks", true);
    apply_options(*ext, rows.front().options);
    // Every output below has the same rectangle and an unnamed page.
    // Its origin, not its dimensions or name, determines the marks.
    unsigned sequence = 0;
    for (auto mode : {Mode::Pages, Mode::Selection, Mode::Document, Mode::Custom, Mode::Layers, Mode::Pages}) {
        Input input;
        input.mode = mode;
        Candidate c{"", "Test", area(0, 0, 100, 60), {}};
        input.document = input.custom = c;
        input.pages = {c};
        c.id = "a";
        input.selection = {c};
        c.id = "art";
        input.layers = {c};
        auto plan = plan_files(input, {pdf}, 72, folder, "trim-" + std::to_string(++sequence));
        ASSERT_EQ(plan.outputs.size(), 1u);
        auto const &file = plan.outputs.front();
        auto result = write_file(*doc, file, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
        ASSERT_EQ(result.outcome, Outcome::Written) << result.reason;
        EXPECT_TRUE(ext->get_param_bool("trimMarks"));
        EXPECT_TRUE(ext->get_param_bool("registrationMarks"));
        EXPECT_FALSE(ext->get_param_bool("preserveHyperlinks"));
        EXPECT_DOUBLE_EQ(ext->get_param_float("trimMarkOffset"), 9.75);
        EXPECT_DOUBLE_EQ(ext->get_param_float("trimMarkWeight"), 0.65);
        EXPECT_EQ(result.report.findings.size(), mode == Mode::Pages ? 0u : 1u) << result.report.details(true);
        auto path = Glib::filename_from_utf8(file.file.filename);
        auto saved = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
        ASSERT_TRUE(saved && saved->isOk());
        ASSERT_EQ(saved->getNumPages(), 1);
        auto const margin = mode == Mode::Pages ? 9.75 + 18 : 0;
        EXPECT_NEAR(saved->getPageMediaWidth(1), 100 + 2 * margin, .01);
        EXPECT_NEAR(saved->getPageMediaHeight(1), 60 + 2 * margin, .01);
    }
}
#endif

TEST_F(ExportWindow, Selection)
{
    check({"selection", area(10, 5, 155, 30), {"a", "b"}, {}, {}}, "ab");
}

TEST_F(ExportWindow, Layers)
{
    check({"layer", area(-50, 5, 215, 115), {"art"}, {}, {}}, "abc");
}

TEST_F(ExportWindow, WholeDrawing)
{
    check({"drawing", area(-50, 5, 215, 115), {}, {}, {}}, "abcd");
}

TEST_F(ExportWindow, Custom)
{
    check({"custom", area(125, 15, 50, 25), {}, {}, {}}, "bd");
    check({"empty", area(300, 300, 40, 25), {}, {}, {}}, "");
}

TEST_F(ExportWindow, OneXUsesPhysicalUnits)
{
    for (auto [width, pixels] : std::initializer_list<std::pair<std::string, int>>{
            {"1080px", 1080}, {"1080", 1080}, {"1080pt", 1080}, {"25.4mm", 72}, {"1in", 72}}) {
        auto single = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' width='" + width + "' height='" + width + "'/>");
        single->ensureUpToDate();
        Input in;
        in.document.area = *single->preferredBounds();
        auto result = plan_files(in, {png}, one_x_dpi(*single), folder, "output");
        ASSERT_EQ(result.outputs.size(), 1u);
        EXPECT_EQ(result.outputs.front().pixels->width, pixels) << width;
        EXPECT_EQ(result.outputs.front().pixels->height, pixels);
        if (width == "1080px") {
            single->setDocumentFilename("test.AI");
            EXPECT_EQ(one_x_dpi(*single), 72);
        }
    }
}

TEST_F(ExportWindow, ScalesExactSizesAndNextFree)
{
    auto in = boards();
    std::vector<Row> rows;
    for (auto scale : {1., 2., 3., 4., .5, 1.5}) {
        auto row = next_size(rows, png.format);
        ASSERT_TRUE(row);
        EXPECT_EQ(row->size.value, scale);
        if (scale == 2) EXPECT_EQ(row->format.suffix, "@2x");
        rows.push_back(*row);
        auto result = plan_files(in, {*row}, one_x_dpi(*doc), folder, "poster");
        ASSERT_EQ(result.outputs.size(), 3u);
        EXPECT_EQ(result.outputs[0].pixels->width, 100 * scale);
        EXPECT_EQ(result.outputs[1].pixels->height, 80 * scale);
        EXPECT_EQ(result.outputs[2].pixels->dpi, 72 * scale);
    }
    EXPECT_FALSE(next_size(rows, png.format));
    rows.erase(rows.begin() + 2);
    EXPECT_EQ(next_size(rows, png.format)->format.suffix, "@3x");
    EXPECT_FALSE(next_size(rows, pdf.format));
    auto result = plan_files(in, {{png.format, {SizeKind::Width, 200}}, {png.format, {SizeKind::Height, 100}},
                                  {png.format, {SizeKind::Dpi, 144}}}, 72, folder, "exact");
    ASSERT_EQ(result.outputs.size(), 9u);
    EXPECT_EQ(result.outputs[0].pixels->height, 120);
    EXPECT_EQ(result.outputs[1].pixels->width, 200);
    EXPECT_EQ(result.outputs[1].pixels->height, 229);
    EXPECT_EQ(result.outputs[4].pixels->width, 88);
    EXPECT_EQ(result.outputs[5].pixels->height, 100);
    EXPECT_EQ(result.outputs[6].pixels->width, 200);
    EXPECT_EQ(result.outputs[7].pixels->width, 140);
    EXPECT_EQ(result.outputs[8].pixels->height, 60);
    Input thin;
    thin.document = {"", "Thin", Geom::Rect::from_xywh(0, 0, .01, 100), {}};
    auto narrow = plan_files(thin, {png}, 96, folder, "");
    ASSERT_EQ(narrow.outputs.size(), 1u);
    EXPECT_EQ(narrow.outputs[0].pixels->width, 1);
#ifdef _WIN32
    thin.document.area = Geom::Rect::from_xywh(0, 0, 16777216, 10);
    EXPECT_EQ(plan_files(thin, {png}, 96, folder, "").state, State::InvalidSize);
#endif
    for (auto invalid : {Size{SizeKind::Scale, 5}, Size{SizeKind::Width, 1.5}, Size{SizeKind::Height, 0},
                         Size{SizeKind::Dpi, 1.e30}}) {
        EXPECT_EQ(plan_files(in, {{png.format, invalid}}, 72, folder, "bad").state, State::InvalidSize);
    }
}

TEST_F(ExportWindow, NamesAndOriginalSize)
{
    auto in = boards();
    in.pages[0].label = "Cover";
    in.pages[1].label = "COVER";
    in.pages[2].label = "Side:1. ";
    png.format.suffix = "@2x";
    png.size.value = 2;
    svg.format.suffix = ".{dpi}";
    auto split = pdf;
    split.format.one_pdf = false;
    auto p = plan_files(in, {png, svg, pdf, split}, 72, folder, "poster");
    ASSERT_EQ(p.state, State::Ready);
    ASSERT_EQ(p.outputs.size(), 10u);
    auto leaf = [&](unsigned i){ return Glib::path_get_basename(p.outputs[i].file.filename); };
    EXPECT_EQ(leaf(0), "poster-Cover@2x.png");
    EXPECT_EQ(leaf(1), "poster-COVER@2x-2.png");
    EXPECT_EQ(leaf(2), "poster-Side_1@2x.png");
    EXPECT_EQ(leaf(3), "poster-Cover.{dpi}.svg");
    EXPECT_EQ(leaf(6), "poster.pdf");
    EXPECT_EQ(p.outputs[6].pages, 3u);
    EXPECT_EQ(p.outputs[6].file.item.pages, (std::vector<std::string>{"front", "back", "detail"}));
    EXPECT_EQ(leaf(7), "poster-Cover.pdf");
    for (unsigned i = 3; i < 10; ++i) {
        EXPECT_FALSE(p.outputs[i].pixels);
        if (i != 6) EXPECT_EQ(p.outputs[i].pages, 1u);
    }
    in.pages.resize(1);
    p = plan_files(in, {png, png, png}, 72, folder, "poster");
    ASSERT_EQ(p.outputs.size(), 3u);
    EXPECT_EQ(leaf(0), "poster@2x.png");
    EXPECT_EQ(leaf(1), "poster@2x-2.png");
    EXPECT_EQ(leaf(2), "poster@2x-3.png");
    p = plan_files(in, {png}, 72, folder, "");
    EXPECT_EQ(leaf(0), "Cover@2x.png");
    png.format.suffix = "N";
    p = plan_files(in, {png}, 72, folder, "CO");
    EXPECT_EQ(leaf(0), "_CON.png");
    png.format.suffix = "/sub";
    EXPECT_EQ(plan_files(in, {png}, 72, folder, "bad").state, State::InvalidName);
}

// Exporting one item again must not aim a row at the file another size of it was written to.
TEST_F(ExportWindow, LabelledFilesKeepSizesApart)
{
    auto in = boards();
    in.pages[0].label = "Cover";
    in.pages[1].label = "COVER";
    in.pages[2].label = "Side:1. ";
    auto twice = png;
    twice.format.suffix = "@2x";
    twice.size.value = 2;
    std::vector<Format> const formats{png.format, twice.format};
    auto leaf = [](PlannedFile const &out) { return Glib::path_get_basename(out.file.filename); };
    for (std::string name : {"poster.v2", ""}) {
        SCOPED_TRACE(name);
        auto const start = name.empty() ? name : name + "-";
        auto const batch = plan_files(in, {png, twice}, 72, folder, name);
        ASSERT_EQ(batch.outputs.size(), 6u);
        // The last file of each page is the one remembered for it.
        EXPECT_EQ(leaf(batch.outputs[3]), start + "Cover@2x.png");
        EXPECT_EQ(leaf(batch.outputs[4]), start + "COVER@2x-2.png");
        EXPECT_EQ(leaf(batch.outputs[5]), start + "Side_1@2x.png");
        std::vector<std::string> const stems{start + "Cover", start + "COVER-2", start + "Side_1"};
        for (unsigned i = 0; i < 3; ++i) {
            auto const &page = in.pages[i];
            auto const stem = labelled_stem(leaf(batch.outputs[3 + i]), page, formats);
            EXPECT_EQ(stem, stems[i]);
            auto one = in;
            one.pages = {page};
            auto const again = plan_files(one, {png, twice}, 72, folder, stem);
            ASSERT_EQ(again.outputs.size(), 2u);
            EXPECT_EQ(leaf(again.outputs[0]), leaf(batch.outputs[i]));
            EXPECT_EQ(leaf(again.outputs[1]), stem + "@2x.png");
            // The name has to stay the same however often the page is exported.
            EXPECT_EQ(labelled_stem(leaf(again.outputs[1]), page, formats), stem);
        }
    }
    auto const &cover = in.pages[0];
    // Without the label, or without a row to add it again, the ending belongs to the name.
    for (auto literal : {"logo@2x.png", "Discover@2x.png", "poster-Cover.png", "poster-Cover@3x.png",
                         "poster-Cover@2x.jpg", "poster-Cover@2x-final.png", "poster-Cover@2x-1.png",
                         "poster-Cover@2x-03.png", "@2x.png", ""}) {
        EXPECT_EQ(labelled_stem(literal, cover, formats), "") << literal;
    }
    EXPECT_EQ(labelled_stem("poster-Cover@2x.png", cover, {png.format}), "");
    EXPECT_EQ(labelled_stem("poster-front@2x.png", {"front", "", {}, {}}, formats), "poster-front");
    EXPECT_EQ(labelled_stem("poster@2x.png", {}, formats), "");
}

TEST_F(ExportWindow, NothingTickedAndMissingFolder)
{
    auto in = boards();
    auto plan = [&] { return plan_files(in, {svg}, 72, folder, "art"); };
    EXPECT_EQ(plan_files(in, {}, 72, folder, "art").state, State::NoFormats);
    in.pages.clear();
    EXPECT_EQ(plan().state, State::NothingTicked);
    in.mode = Mode::Layers;
    EXPECT_EQ(plan().state, State::NothingTicked);
    in.mode = Mode::Selection;
    EXPECT_EQ(plan().state, State::NoSelection);
    in.selection = {{"a", "First", area(10, 5, 25, 30), {}}, {"b", "Second", area(130, 20, 35, 15), {}}};
    in.hide = true;
    EXPECT_EQ(plan().outputs.size(), 1u);
    in.each = true;
    auto p = plan();
    ASSERT_EQ(p.outputs.size(), 2u);
    EXPECT_EQ(p.outputs[0].file.item.objects, (std::vector<std::string>{"a"}));
    EXPECT_EQ(Glib::path_get_basename(p.outputs[1].file.filename), "art-Second.svg");
    in.selection[1].label.clear();
    p = plan();
    EXPECT_EQ(Glib::path_get_basename(p.outputs[1].file.filename), "art-b.svg");
    folder = Glib::build_filename(folder, "absent");
    EXPECT_EQ(plan().state, State::MissingFolder);
    EXPECT_FALSE(g_file_test(folder.c_str(), G_FILE_TEST_EXISTS));
}

TEST_F(ExportWindow, CancelAndStaleObjectsLeaveNoFile)
{
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE));
    ASSERT_TRUE(ext);
    auto input = boards();
    input.hide = true;
    input.selection.push_back({"gone", "Object", area(0, 0, 20, 20), {}});
    auto p = plan_files(input, {svg}, 72, folder, "objects");
    ASSERT_EQ(p.outputs.size(), 3u);
    auto const &first = p.outputs.front();
    auto result = write_file(*doc, first, *ext, Colors::Color(0), Extension::MissingLinkAction::Cancel, false);
    EXPECT_EQ(result.outcome, Outcome::Cancelled);
    EXPECT_EQ(summarize({result}).cancelled, 1u);
    result = write_file(*doc, first, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
    EXPECT_EQ(result.outcome, Outcome::Failed);
    EXPECT_FALSE(result.reason.empty());
    EXPECT_FALSE(result.report.written);
    EXPECT_FALSE(g_file_test(Glib::filename_from_utf8(first.file.filename).c_str(), G_FILE_TEST_EXISTS));
}

TEST_F(ExportWindow, WritesPixelsFailedRetryAndCancel)
{
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_RASTER_PNG));
    ASSERT_TRUE(ext);
    auto plan = [&] { return plan_files(boards(), {png}, one_x_dpi(*doc), folder, "cards"); };
    auto p = plan();
    ASSERT_EQ(p.outputs.size(), 3u);
    EXPECT_EQ(p.replacements, 0u);
    auto write = [&](PlannedFile const &file, bool replace, std::function<bool(float)> const &cb = {}) {
        return write_file(*doc, file, *ext, Colors::Color(0xffffffff), Extension::MissingLinkAction::RequirePresent,
                          replace, cb);
    };
    auto second = Glib::filename_from_utf8(p.outputs[1].file.filename);
    Glib::file_set_contents(second, "unchanged");
    // A conflict appeared after planning. Continue with the third file.
    std::vector<Result> results;
    for (auto const &file : p.outputs) results.push_back(write(file, true));
    auto summary = summarize(results);
    ASSERT_EQ(summary.written, 2u) << results[0].reason;
    EXPECT_EQ(summary.failed, (std::vector<std::size_t>{1}));
    EXPECT_FALSE(results[1].reason.empty());
    EXPECT_EQ(Glib::file_get_contents(second), "unchanged");
    p = plan();
    ASSERT_EQ(p.replacements, 3u);
    EXPECT_EQ(write(p.outputs[1], false).outcome, Outcome::Cancelled);
    EXPECT_EQ(write(p.outputs[1], true, [](float f) { return f < 1; }).outcome, Outcome::Cancelled);
    EXPECT_EQ(Glib::file_get_contents(second), "unchanged");
    results[1] = write(p.outputs[1], true);
    EXPECT_EQ(summarize(results).written, 3u);
    for (auto const &file : p.outputs) {
        auto img = gdk_pixbuf_new_from_file(Glib::filename_from_utf8(file.file.filename).c_str(), nullptr);
        ASSERT_TRUE(img);
        EXPECT_EQ(gdk_pixbuf_get_width(img), file.pixels->width);
        EXPECT_EQ(gdk_pixbuf_get_height(img), file.pixels->height);
        g_object_unref(img);
    }
}

TEST_F(ExportWindow, EmptyBaseTemplateAndOpenedFile)
{
    ASSERT_STREQ(doc->getDocumentBase(), "");
    EXPECT_EQ(export_directory(folder, doc->getDocumentBase()), folder);
    EXPECT_EQ(export_directory(folder, nullptr), folder);
    EXPECT_EQ(export_directory("relative", ""), Glib::filename_to_utf8(Glib::build_filename(Glib::get_home_dir(), "relative")));
    auto source = Glib::build_filename(Glib::filename_from_utf8(folder), "example.svg");
    Glib::file_set_contents(source, "<svg xmlns='http://www.w3.org/2000/svg'/>");
    auto fresh = SPDocument::createNewDoc(source.c_str(), true);
    ASSERT_TRUE(fresh);
    EXPECT_EQ(fresh->getDocumentFilename(), nullptr);
    EXPECT_EQ(Glib::filename_to_utf8(fresh->getDocumentBase()), folder);
    doc->setDocumentFilename(source.c_str());
    EXPECT_EQ(Glib::filename_to_utf8(doc->getDocumentBase()), folder);
    EXPECT_EQ(export_directory(".", doc->getDocumentBase()), folder);
    for (double base : {72., 96.}) {
        for (double scale : {.5, 1., 1.5, 2., 3., 4.}) {
            auto size = hinted_size(base * scale, base);
            EXPECT_EQ(size.kind, SizeKind::Scale);
            EXPECT_EQ(size.value, scale);
        }
        EXPECT_EQ(hinted_size(300., base).kind, SizeKind::Dpi);
    }
}

TEST_F(ExportWindow, FortyBoardsKeepTheirPictures)
{
    ExportTileModel ticks;
    ExportThumbnails cache;
    std::vector<Tile> pages;
    for (int i = 0; i < 40; ++i) {
        auto id = "board" + std::to_string(i);
        pages.push_back({{id, id, area(i * 120, 0, 100, 60), {}}});
    }
    ticks.replace(Mode::Pages, pages);
    auto drawing = std::make_shared<Drawing>();
    auto key = SPItem::display_key_new(1);
    drawing->setRoot(doc->getRoot()->invoke_show(*drawing, key, SP_ITEM_SHOW_DISPLAY));
    unsigned renders = 0;
    auto refresh = [&](std::size_t count) {
        auto plan = plan_files(ticks.input(false, false, {}), {png}, 72, folder, "drawing");
        EXPECT_EQ(plan.outputs.size(), count);
        for (auto const &tile : ticks.tiles()) {
            auto image = cache.get(tile, [&](auto const &board) -> Surface {
                ++renders;
                return UI::Preview::render_preview(doc.get(), drawing, 0xffffff00, nullptr, 300, 248, board.item.area);
            });
            EXPECT_TRUE(image);
        }
    };
    refresh(40);
    EXPECT_EQ(renders, 40u);
    ticks.toggle(1, false);
    refresh(39);
    ticks.toggle(8, true);
    refresh(32);
    png.format.suffix = "-small";
    refresh(32);
    folder = Glib::path_get_dirname(folder);
    refresh(32);
    ticks.all(false);
    refresh(0);
    ticks.toggle(3, false);
    ticks.toggle(5, true);
    refresh(3);
    ticks.replace(Mode::Selection, {});
    EXPECT_EQ(plan_files(ticks.input(false, false, {}), {png}, 72, folder, "drawing").state, State::NoSelection);
    ticks.replace(Mode::Pages, pages);
    refresh(3);
    EXPECT_EQ(renders, 40u);
    cache.invalidate(area(365, 10, 5, 5));
    refresh(3);
    EXPECT_EQ(renders, 41u);
    doc->getRoot()->invoke_hide(key);
}

TEST_F(ExportWindow, GridFocusOrder)
{
    auto move = [](int i, Move m) { return move_focus(i, 40, 3, 2, m); };
    EXPECT_EQ(move(0, Move::Left), 0);
    EXPECT_EQ(move(2, Move::Right), 3);
    EXPECT_EQ(move(5, Move::Down), 8);
    EXPECT_EQ(move(5, Move::Up), 2);
    EXPECT_EQ(move(5, Move::PageDown), 11);
    EXPECT_EQ(move(5, Move::PageUp), 0);
    EXPECT_EQ(move(2, Move::End), 39);
    EXPECT_EQ(move(39, Move::Home), 0);
    EXPECT_EQ(move(38, Move::Down), 39);
    EXPECT_EQ(move_focus(0, 0, 3, 2, Move::Right), -1);
}

TEST_F(ExportWindow, ExactSizeCalculations)
{
    Input in;
    in.document.area = Geom::Rect::from_xywh(0, 0, 192, 96);
    auto const result = plan_files(in, {{png.format, read_size(SizeKind::Width, "2 * (120 px + 20)")},
                                        {png.format, read_size(SizeKind::Height, "900PX / 3")},
                                        {png.format, read_size(SizeKind::Dpi, "601 dpi / 2")}},
                                   72, folder, "exact");
    ASSERT_EQ(result.outputs.size(), 3u);
    EXPECT_EQ(result.outputs[0].pixels->width, 280);
    EXPECT_EQ(result.outputs[1].pixels->height, 300);
    EXPECT_EQ(result.outputs[2].pixels->dpi, 300.5);
    EXPECT_EQ(result.outputs[2].pixels->width, 601);

    auto invalid = [&](SizeKind kind, char const *entry) {
        png.size = read_size(kind, entry);
        EXPECT_EQ(plan_files(in, {png}, 72, folder, "bad").state, State::InvalidSize) << entry;
    };
    invalid(SizeKind::Width, "2 in");
    invalid(SizeKind::Width, "300 dpi");
    invalid(SizeKind::Height, "601 px / 2");
    invalid(SizeKind::Height, "30 - 40");
    invalid(SizeKind::Dpi, "300 +");
    invalid(SizeKind::Dpi, "150 / 0");
    invalid(SizeKind::Dpi, "1e8 * 2");
}

TEST_F(ExportWindow, ExactSizeSurvivesReopen)
{
    auto inch = SPDocument::createNewDocFromMem(
        "<svg xmlns='http://www.w3.org/2000/svg' width='1in' height='1in'/>"sv);
    ASSERT_TRUE(inch);
    inch->ensureUpToDate();
    Input in;
    in.document.area = *inch->preferredBounds();
    auto const base = one_x_dpi(*inch);
    // Ten significant digits used to turn the first value into 300.5 DPI, hence 301 px.
    for (auto dpi : {300.49999999, 300.5, 300.50000001}) {
        SCOPED_TRACE(size_text(dpi));
        png.size = hinted_size(dpi, base);
        EXPECT_EQ(png.size.kind, SizeKind::Dpi);
        auto const saved = decode_rows(encode_rows({{png, "raster", {}}}));
        ASSERT_EQ(saved.size(), 1u);
        // The controls display the stored number and read it back on every row edit.
        png.size = read_size(saved[0].row.size.kind, size_text(saved[0].row.size.value));
        EXPECT_EQ(png.size.value, dpi);
        auto const plan = plan_files(in, {png}, base, folder, "inch");
        ASSERT_EQ(plan.outputs.size(), 1u);
        ASSERT_TRUE(plan.outputs[0].pixels);
        EXPECT_EQ(plan.outputs[0].pixels->width, dpi < 300.5 ? 300 : 301);
    }
    EXPECT_EQ(read_size(SizeKind::Dpi, "3.0049999999e+2").value, 300.49999999);
    EXPECT_EQ(read_size(SizeKind::Dpi, "6.0099999998e+2 DPI / 2").value, 300.49999999);
    EXPECT_EQ(size_text(1.5), "1.5");
}

TEST_F(ExportWindow, StoredHintNearAPresetKeepsItsPixels)
{
    Input in;
    auto pixels = [&](Size size, double base) {
        png.size = size;
        auto const plan = plan_files(in, {png}, base, folder, "hint");
        return plan.outputs.at(0).pixels.value();
    };
    // What a later export gets from the DPI that this one leaves on the drawing.
    auto reopened = [&](Pixels const &exported, double base) {
        auto root = doc->getRoot();
        root->setExportDpi(Geom::Point(exported.dpi, exported.dpi));
        return pixels(hinted_size(root->getExportDpi().x(), base), base);
    };

    // A DPI entered just below 1x, for a width of 100.5 px.
    in.document.area = Geom::Rect::from_xywh(0, 0, 100.5, 40);
    auto exported = pixels({SizeKind::Dpi, 95.999999}, 96);
    EXPECT_EQ(exported.width, 100);
    EXPECT_EQ(pixels({SizeKind::Scale, 1}, 96).width, 101);
    EXPECT_EQ(reopened(exported, 96).width, 100);

    // An exact width can lead there too. This is 110 x 100.5 pt in mm with eight digits, which makes
    // both sides slightly longer. A width of 110 px then takes a little less than 72 DPI.
    in.document.area = Geom::Rect::from_xywh(0, 0, 38.805556 * 96 / 25.4, 35.454167 * 96 / 25.4);
    exported = pixels({SizeKind::Width, 110}, 72);
    EXPECT_EQ(exported.width, 110);
    EXPECT_EQ(exported.height, 100);
    EXPECT_EQ(pixels({SizeKind::Scale, 1}, 72).height, 101);
    auto const again = reopened(exported, 72);
    EXPECT_EQ(again.width, 110);
    EXPECT_EQ(again.height, 100);
}

TEST_F(ExportWindow, InvalidExactSizeKeepsOtherRows)
{
    for (auto entry : {"nan", "-inf", "1e999", "300px", ""}) {
        EXPECT_EQ(read_size(SizeKind::Dpi, entry).value, 0) << entry;
    }
    auto check = [&](std::string const &encoded) {
        auto const rows = decode_rows(encoded);
        ASSERT_EQ(rows.size(), 3u);
        EXPECT_EQ(rows.front().row.size.value, 2);
        EXPECT_EQ(rows.back().row.size.value, 3);
        EXPECT_EQ(rows.back().row.format.suffix, "@3x");
        auto const &bad = rows[1];
        EXPECT_EQ(bad.row.size.kind, SizeKind::Dpi);
        EXPECT_EQ(bad.row.size.value, 0);
        EXPECT_EQ(bad.row.format.suffix, " fix me");
        EXPECT_EQ(bad.options.at("quality"), "95");
        png.size = bad.row.size;
        EXPECT_EQ(plan_files(boards(), {png}, 72, folder, "invalid").state, State::InvalidSize);
    };
    // Profiles written before validation can still contain a non-finite value.
    auto const old = R"("png" 0 2 "@2x" 1 0 "png" 3 inf " fix me" 1 1 "quality" "95" "png" 0 3 "@3x" 1 0 )"sv;
    auto *encoded = g_base64_encode(reinterpret_cast<guchar const *>(old.data()), old.size());
    auto cleanup = scope_exit([&] { g_free(encoded); });
    check(encoded);
    Row twice{{".png", "@2x"}, {SizeKind::Scale, 2}};
    Row triple{{".png", "@3x"}, {SizeKind::Scale, 3}};
    png.format.suffix = " fix me";
    png.size = {SizeKind::Dpi, std::numeric_limits<double>::quiet_NaN()};
    check(encode_rows({{twice, "png", {}}, {png, "png", {{"quality", "95"}}}, {triple, "png", {}}}));
}

TEST_F(ExportWindow, RowsRetainIndividualSettings)
{
    png.format.suffix = " – new @2x";
    png.size = {SizeKind::Width, 1200};
    pdf.format.one_pdf = false;
    Options options{{"quality", "90"}, {"string", "two words=one\nline"}};
    auto rows = decode_rows(encode_rows({{png, "raster", options}, {pdf, "paper", {}}}));
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].row.format.suffix, png.format.suffix);
    EXPECT_EQ(rows[0].row.size.kind, SizeKind::Width);
    EXPECT_EQ(rows[0].row.size.value, 1200);
    EXPECT_EQ(rows[0].options, options);
    EXPECT_EQ(rows[1].id, "paper");
    EXPECT_FALSE(rows[1].row.format.one_pdf);
    EXPECT_TRUE(rows[1].options.empty());
    EXPECT_TRUE(decode_rows("unreadable").empty());
}

TEST_F(ExportWindow, WriterSettingsAreScopedToTheRow)
{
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_RASTER_PNG));
    ASSERT_TRUE(ext);
    auto original = read_options(*ext);
    ASSERT_TRUE(original.contains("png_interlacing"));
    auto changed = original;
    bool first = ext->get_param_bool("png_interlacing", false);
    changed["png_interlacing"] = first ? "false" : "true";
    apply_options(*ext, changed);
    EXPECT_EQ(ext->get_param_bool("png_interlacing", false), !first);
    apply_options(*ext, original);
    EXPECT_EQ(read_options(*ext), original);
}

TEST_F(ExportWindow, LaTeXPlansBothNamesPerArtboard)
{
    Recipe saved{pdf, "org.inkscape.output.pdf.capypdf", {{"textToPath", "LaTeX"}}};
    auto decoded = decode_rows(encode_rows({saved}));
    ASSERT_EQ(decoded.size(), 1u);
    // The format selector resolves the extension from the installed ID on reload.
    decoded.front().row.format.extension = ".pdf";
    decoded.front().row.format.raster = false;
    auto const pair = decoded.front().planned_row();
    ASSERT_TRUE(pair.format.latex);
    auto const input = boards();
    auto plan = plan_files(input, {pair, pdf}, 72, folder, "drawing");
    ASSERT_EQ(plan.state, State::Ready);
    ASSERT_EQ(plan.outputs.size(), 4u);
    EXPECT_EQ(plan.file_count(), 7u);
    for (unsigned i = 0; i < 3; ++i) {
        auto const &out = plan.outputs[i];
        EXPECT_EQ(out.pages, 1u);
        EXPECT_EQ(out.latex_conflict, false);
        EXPECT_TRUE(out.latex_name().ends_with("-" + input.pages[i].label + ".pdf_tex"));
    }
    EXPECT_EQ(plan.outputs.back().pages, 3u);
    EXPECT_FALSE(plan.outputs.back().latex_conflict);
    auto const side = Glib::filename_from_utf8(plan.outputs[1].latex_name());
    Glib::file_set_contents(side, "prior text");
    ExportRun run(plan_files(input, {pair}, 72, folder, "drawing"));
    ASSERT_EQ(run.plan.replacements, 1u);
    EXPECT_FALSE(run.plan.outputs[1].file.conflict);
    EXPECT_EQ(run.plan.outputs[1].latex_conflict, true);
    run.results[1].outcome = Outcome::Failed;
    Glib::file_set_contents(Glib::filename_from_utf8(run.plan.outputs[1].file.filename), "prior graphic");
    run.retry();
    EXPECT_EQ(run.pending, std::vector<std::size_t>{1});
    EXPECT_EQ(run.plan.replacements, 2u);
    EXPECT_TRUE(run.plan.outputs[1].file.conflict);
    EXPECT_EQ(Glib::file_get_contents(side), "prior text");

    // Reserve the companion name even if a distinct writer could use it as a main file.
    Row separate{{".pdf_tex", "", 96, false}, {}};
    for (auto rows : {std::vector{pair, separate}, std::vector{separate, pair}}) {
        auto both = plan_files(input, rows, 72, folder, "drawing");
        ASSERT_EQ(both.outputs.size(), 6u);
        EXPECT_EQ(both.file_count(), 9u);
        EXPECT_TRUE(both.outputs[3].file.filename.ends_with("-2" + rows.back().format.extension));
    }
    saved.id = "other";
    EXPECT_FALSE(saved.planned_row().format.latex);
}

TEST_F(ExportWindow, LaTeXCompanionUsesFinalGraphicName)
{
    // Test the real renderers. A UUID in includegraphics makes a pair unusable.
    if (!Extension::db.get(SP_MODULE_KEY_PRINT_CAIRO_PS)) Extension::Internal::CairoPsOutput::init();
    if (!Extension::db.get(SP_MODULE_KEY_PRINT_CAIRO_EPS)) Extension::Internal::CairoEpsOutput::init();
    std::vector<char const *> writers{SP_MODULE_KEY_PRINT_CAIRO_PS, SP_MODULE_KEY_PRINT_CAIRO_EPS};
#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER)
    if (!Extension::db.get("org.inkscape.output.pdf.capypdf")) Extension::Internal::PdfOutput::init();
    writers.push_back("org.inkscape.output.pdf.capypdf");
#endif
    load_placements(R"svg(<rect x="5" y="5" width="20" height="24" fill="blue"/>
      <text x="35" y="20" font-family="sans-serif">Proof</text>)svg");
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    Input input;
    input.document = {"drawing", "Drawing", {Geom::Point(0, 0), Geom::Point(100, 50)}, {}};
    for (auto id : writers) {
        SCOPED_TRACE(id);
        auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(id));
        ASSERT_TRUE(ext);
        auto const original = read_options(*ext);
        auto const gui = ext->get_gui();
        auto restore = scope_exit([&] { apply_options(*ext, original); ext->set_gui(gui); });
        ext->set_gui(false);
        apply_options(*ext, {{"textToPath", "LaTeX"}});
        Recipe recipe{{{ext->get_extension(), "", 96, false}, {}}, id, read_options(*ext)};
        ASSERT_TRUE(recipe.planned_row().format.latex);
        auto p = plan_files(input, {recipe.planned_row()}, 72, folder, "Two parts");
        ASSERT_EQ(p.outputs.size(), 1u);
        auto const &out = p.outputs.front();
        auto r = write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false);
        ASSERT_EQ(r.outcome, Outcome::Written) << r.reason;
        EXPECT_TRUE(r.report.written);
        auto const main = Glib::filename_from_utf8(out.file.filename);
        EXPECT_FALSE(Glib::file_get_contents(main).empty());
        auto const tex = Glib::file_get_contents(main + "_tex");
        EXPECT_NE(tex.find("Proof"), std::string::npos);
        EXPECT_NE(tex.find("\\includegraphics["), std::string::npos);
        EXPECT_NE(tex.find("]{" + Glib::path_get_basename(main) + "}"), std::string::npos);
        EXPECT_EQ(tex.find(".proof-"), std::string::npos);
    }
    for (auto const &name : Glib::Dir(Glib::filename_from_utf8(folder))) EXPECT_FALSE(name.starts_with(".proof-"));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

#if defined(WITH_CAPYPDF) && defined(WITH_POPPLER)
TEST_F(ExportWindow, LaTeXPairCancellationAndReplacement)
{
    auto constexpr id = "org.inkscape.output.pdf.capypdf";
    if (!Extension::db.get(id)) Extension::Internal::PdfOutput::init();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(id));
    ASSERT_TRUE(ext);
    auto const original = read_options(*ext);
    auto const gui = ext->get_gui();
    auto restore = scope_exit([&] { apply_options(*ext, original); ext->set_gui(gui); });
    ext->set_gui(false);
    apply_options(*ext, {{"textToPath", "LaTeX"}});
    Recipe recipe{pdf, id, read_options(*ext)};
    auto input = boards();
    input.pages.resize(1);
    auto p = plan_files(input, {recipe.planned_row()}, 72, folder, "pair");
    ASSERT_EQ(p.outputs.size(), 1u);
    auto &out = p.outputs.front();
    ASSERT_EQ(out.latex_conflict, false);
    auto const graphic = Glib::filename_from_utf8(out.file.filename);
    std::string const tex = graphic + "_tex";
    auto write = [&](bool replace, ExportRun::Progress const &poll = {}) {
        return write_file(*doc, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, replace, poll);
    };
    EXPECT_EQ(write(false, [](float value) { return value < 1; }).outcome, Outcome::Cancelled);
    EXPECT_FALSE(g_file_test(graphic.c_str(), G_FILE_TEST_EXISTS));
    EXPECT_FALSE(g_file_test(tex.c_str(), G_FILE_TEST_EXISTS));

    // An arrival after the prompt cannot become an approved replacement.
    auto late = write(true, [&](float value) {
        if (value == 1) Glib::file_set_contents(tex, "arrived");
        return true;
    });
    EXPECT_EQ(late.outcome, Outcome::Failed);
    EXPECT_FALSE(g_file_test(graphic.c_str(), G_FILE_TEST_EXISTS));
    EXPECT_EQ(Glib::file_get_contents(tex), "arrived");
    EXPECT_EQ(out.refresh_conflicts(), 1u);
    EXPECT_EQ(write(false).outcome, Outcome::Cancelled);
    Glib::file_set_contents(graphic, "old graphic");
    EXPECT_EQ(out.refresh_conflicts(), 2u);
    {
        auto const key = "PROOF_TEST_PDF_FAILURE";
        std::optional<std::string> prior;
        if (auto old = g_getenv(key)) prior = old;
        auto reset = scope_exit([&] { if (prior) g_setenv(key, prior->c_str(), true); else g_unsetenv(key); });
        g_setenv(key, ("latex-companion:" + out.file.filename).c_str(), true);
        auto failed = write(true);
        EXPECT_EQ(failed.outcome, Outcome::Failed);
        EXPECT_FALSE(failed.report.written);
        EXPECT_NE(failed.reason.find("LaTeX companion"), std::string::npos) << failed.reason;
        EXPECT_EQ(Glib::file_get_contents(graphic), "old graphic");
        EXPECT_EQ(Glib::file_get_contents(tex), "arrived");
    }
    auto success = write(true);
    ASSERT_EQ(success.outcome, Outcome::Written) << success.reason;
    EXPECT_TRUE(Glib::file_get_contents(graphic).starts_with("%PDF-"));
    EXPECT_NE(Glib::file_get_contents(tex).find("]{pair.pdf}"), std::string::npos);
    for (auto const &name : Glib::Dir(Glib::filename_from_utf8(folder))) EXPECT_FALSE(name.starts_with(".proof-"));

    // Ignore neither a stale paired plan nor an unplanned side file.
    out.latex_conflict.reset();
    EXPECT_EQ(write(true).outcome, Outcome::Failed);
    out.latex_conflict = true;
    apply_options(*ext, {{"textToPath", "embed"}});
    EXPECT_EQ(write(true).outcome, Outcome::Failed);
}
#endif

TEST_F(ExportWindow, RetryOnlyFailuresAndRecheckDestinations)
{
    ExportRun run(plan_files(boards(), {svg}, 72, folder, "drawing"));
    auto snapshot = doc->copy();
    doc.reset();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_OUTPUT_SVG));
    ASSERT_TRUE(ext);
    auto write = [&](PlannedFile const &out, ExportRun::Progress const &poll) {
        if (run.position == 1) throw std::runtime_error("disk full");
        return write_file(*snapshot, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false, poll);
    };
    while (run.active()) run.next(write, {});
    EXPECT_EQ(summarize(run.results).written, 2u);
    ASSERT_EQ(run.results[1].reason, "disk full");
    auto path = Glib::filename_from_utf8(run.plan.outputs[1].file.filename);
    Glib::file_set_contents(path, "arrived after failure");
    run.retry();
    ASSERT_EQ(run.pending, std::vector<std::size_t>{1});
    EXPECT_EQ(run.plan.replacements, 1u);
    // Declining replacement leaves the failed row eligible for another try.
    EXPECT_EQ(Glib::file_get_contents(path), "arrived after failure");
    run.retry();
    run.next([&](PlannedFile const &out, ExportRun::Progress const &poll) {
        return write_file(*snapshot, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, true, poll);
    }, {});
    EXPECT_NE(Glib::file_get_contents(path), "arrived after failure");
    EXPECT_EQ(summarize(run.results).written, 3u);
}

// An export holds a crop of the drawing. Approving "Replace" must not put it in place of the original.
TEST_F(ExportWindow, OpenDocumentIsNeverReplaced)
{
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_OUTPUT_SVG));
    ASSERT_TRUE(ext);
    auto const dir = Glib::filename_from_utf8(folder);
    auto beside = [&](char const *leaf) { return Glib::build_filename(dir, leaf); };
    std::string const artwork = "<svg xmlns='http://www.w3.org/2000/svg'/>";
    auto const source = beside("art.svg");
    Glib::file_set_contents(source, artwork);
    // The window writes from a copy, which need not know where the drawing was saved.
    auto snapshot = doc->copy();
    snapshot->setDocumentFilename(nullptr);
    doc->setDocumentFilename(source.c_str());
    Input input;
    input.document = {"drawing", "Drawing", area(0, 0, 100, 60), {}};
    auto write = [&](PlannedFile const &out, std::string const &open, std::function<bool(float)> const &poll = {}) {
        return write_file(*snapshot, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, true, poll, open);
    };
    auto refused = [&](std::string const &name, std::string const &open) {
        SCOPED_TRACE(name + " for " + open);
        auto const plan = plan_files(input, {svg}, 72, folder, name, open);
        EXPECT_EQ(plan.state, State::OpenDocument);
        ASSERT_EQ(plan.outputs.size(), 1u);
        EXPECT_EQ(plan.open_document, plan.outputs[0].file.filename);
        // The writer refuses as well, even with a replacement approved.
        EXPECT_TRUE(plan.outputs[0].file.conflict);
        auto const result = write(plan.outputs[0], open);
        EXPECT_EQ(result.outcome, Outcome::Failed);
        EXPECT_NE(result.reason.find(name + ".svg"), std::string::npos) << result.reason;
        EXPECT_FALSE(result.report.written);
        EXPECT_EQ(Glib::file_get_contents(source), artwork);
        EXPECT_EQ(Glib::file_get_contents(beside((name + ".svg").c_str())), artwork);
    };
    refused("art", source);
    refused("art", Glib::build_filename(dir, "..", Glib::path_get_basename(dir), ".", "art.svg"));
#ifdef G_OS_WIN32
    refused("ART", source);
#endif
    // Not every filesystem or Windows account can create links.
    auto native = [](std::string const &name) { return std::filesystem::path(std::u8string(name.begin(), name.end())); };
    std::error_code error;
    std::filesystem::create_hard_link(native(source), native(beside("linked.svg")), error);
    if (!error) refused("linked", source);
    else GTEST_LOG_(INFO) << "Hard link not checked: " << error.message();
    std::filesystem::create_symlink(native(source), native(beside("pointer.svg")), error);
    if (!error) refused("pointer", source);
    else GTEST_LOG_(INFO) << "Symbolic link not checked: " << error.message();

    // A LaTeX companion is a second destination of the same output.
    auto pair = pdf;
    pair.format.latex = true;
    auto plan = plan_files(input, {pair}, 72, folder, "pair", beside("pair.pdf_tex"));
    EXPECT_EQ(plan.state, State::OpenDocument);
    EXPECT_TRUE(plan.open_document.ends_with("pair.pdf_tex"));
    EXPECT_EQ(plan_files(input, {pair}, 72, folder, "pair", source).state, State::Ready);

    // Without a separate path, the document passed to the writer is the one to protect.
    plan = plan_files(input, {svg}, 72, folder, "art");
    ASSERT_EQ(plan.state, State::Ready);
    ASSERT_EQ(plan.replacements, 1u);
    EXPECT_EQ(write_file(*doc, plan.outputs[0], *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, true).outcome,
              Outcome::Failed);
    EXPECT_EQ(Glib::file_get_contents(source), artwork);

    // Any other existing file can still be replaced, unless the drawing is saved there during the write.
    auto const other = beside("other.svg");
    Glib::file_set_contents(other, "earlier export");
    plan = plan_files(input, {svg}, 72, folder, "other", source);
    ASSERT_EQ(plan.state, State::Ready);
    EXPECT_EQ(plan.replacements, 1u);
    auto open = source;
    auto result = write(plan.outputs[0], open, [&](float value) {
        if (value == 1) open = other;
        return true;
    });
    EXPECT_EQ(result.outcome, Outcome::Failed);
    EXPECT_EQ(Glib::file_get_contents(other), "earlier export");
    result = write(plan.outputs[0], source);
    EXPECT_EQ(result.outcome, Outcome::Written) << result.reason;
    EXPECT_NE(Glib::file_get_contents(other), "earlier export");
    EXPECT_EQ(Glib::file_get_contents(source), artwork);

    // If the drawing takes a planned name later on, only that file fails. It stays
    // refused on Retry until the drawing is saved somewhere else.
    auto second = svg;
    second.format.suffix = "-copy";
    ExportRun run(plan_files(input, {svg, second}, 72, folder, "art"));
    ASSERT_EQ(run.plan.outputs.size(), 2u);
    open = source;
    auto next = [&](PlannedFile const &out, ExportRun::Progress const &poll) { return write(out, open, poll); };
    while (run.active()) run.next(next, {});
    EXPECT_EQ(summarize(run.results).written, 1u);
    EXPECT_EQ(summarize(run.results).failed, std::vector<std::size_t>{0});
    run.retry();
    EXPECT_EQ(run.plan.replacements, 1u);
    run.next(next, {});
    EXPECT_EQ(run.results[0].outcome, Outcome::Failed);
    EXPECT_EQ(Glib::file_get_contents(source), artwork);
    open = beside("moved.svg");
    run.retry();
    run.next(next, {});
    EXPECT_EQ(run.results[0].outcome, Outcome::Written) << run.results[0].reason;
    EXPECT_NE(Glib::file_get_contents(source), artwork);
    for (auto const &name : Glib::Dir(dir)) EXPECT_FALSE(name.starts_with(".proof-"));
}

TEST_F(ExportWindow, CloseDuringWrite)
{
    ExportRun run(plan_files(boards(), {png}, 72, folder, "drawing"));
    auto snapshot = doc->copy();
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(SP_MODULE_KEY_RASTER_PNG));
    ASSERT_TRUE(ext);
    run.next([&](PlannedFile const &out, ExportRun::Progress const &poll) {
        return write_file(*snapshot, out, *ext, Colors::Color(0), Extension::MissingLinkAction::RequirePresent, false, poll);
    }, [&](float) {
        run.cancel();
        doc.reset();
        return true;
    });
    EXPECT_FALSE(run.active());
    EXPECT_TRUE(run.cancelled());
    EXPECT_EQ(summarize(run.results).cancelled, 3u);
    for (auto const &out : run.plan.outputs) {
        EXPECT_FALSE(g_file_test(Glib::filename_from_utf8(out.file.filename).c_str(), G_FILE_TEST_EXISTS));
    }
}
} // namespace
