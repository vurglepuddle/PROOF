// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Test the multi-page functionality of Inkscape
 *
 * Authors:
 *   Martin Owens
 *
 * Copyright (C) 2025 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <gtest/gtest.h>

#include <src/document.h>
#include <src/inkscape.h>
#include <src/object/sp-page.h>
#include <src/object/sp-rect.h>
#include <src/page-manager.h>

#include "geom-predicates.h"
#include "document-undo.h"
#include "ui/toolbar/page-input.h"
#include "xml/repr.h"

using namespace Inkscape;
using namespace Inkscape::XML;
using namespace std::literals;

namespace Paper = Inkscape::UI::Toolbar::PageInput;

class PageInputTest : public ::testing::Test {
protected:
    static void SetUpTestCase() { if (!Application::exists()) Application::create(false); }

    void SetUp() override
    {
        doc = SPDocument::createNewDocFromMem(R"xml(
          <svg width="200" height="300" viewBox="0 0 100 100" preserveAspectRatio="none"
               xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
               xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
            <sodipodi:namedview inkscape:document-units="px"/>
            <rect width="10" height="10"/>
          </svg>)xml"sv);
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        ASSERT_FALSE(doc->getPageManager().hasPages());
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::clearUndo(doc.get());
        doc->setModifiedSinceSave(false);
    }

    std::unique_ptr<SPDocument> doc;
};

TEST_F(PageInputTest, CustomSizeKeepsShorthandAndEvaluatesBothSides)
{
    auto check = [&](std::string const &input, double w, double h) {
        SCOPED_TRACE(input);
        auto const size = Paper::parseSize(input, *doc->getDisplayUnit());
        ASSERT_TRUE(size);
        EXPECT_NEAR((*size)[Geom::X], w, 1e-8);
        EXPECT_NEAR((*size)[Geom::Y], h, 1e-8);
    };
    check("15x10cm", 15 * 96 / 2.54, 10 * 96 / 2.54);
    check("15x10CM", 15 * 96 / 2.54, 10 * 96 / 2.54);
    check("15\tx 10cm", 15 * 96 / 2.54, 10 * 96 / 2.54);
    check("8.5 IN x 11", 8.5 * 96, 11 * 96);
    check("10in x 100mm", 960, 100 * 96 / 25.4);
    check("20',40\"", 20 * 12 * 96, 40 * 96);
    check("30,4-40.2", 30.4, 40.2);
    check("12 14", 12, 14);
    check("15*19", 15, 19);
    check("30.2 × 45.1 px", 30.2, 45.1);
    check("12pt X 18pt", 16, 24);
    check("(210mm + 6mm) x 297mm", 216 * 96 / 25.4, 297 * 96 / 25.4);
    check("1/8 in × 3in / 4", 12, 72);
    check("12px * 2 x 24px + 6pt", 24, 32);
    check("10px+2pxx10px-2px", 12, 8);
    for (auto bad : {"", "5x", "-1x2", "10px x 0", "210mm + x 297mm", "20px x 2in/0",
                     "4 × 5 × 6", "(20 x 40) extra", "4x2deg", "1e999 x 1", "1e40 x 2", "1x-5"}) {
        EXPECT_FALSE(Paper::parseSize(bad, *doc->getDisplayUnit())) << bad;
    }
    EXPECT_FALSE(Paper::parseSize(std::string(320, '9') + "x20", *doc->getDisplayUnit()));
}

TEST_F(PageInputTest, EditingOneMarginKeepsAllUntouchedDigits)
{
    ASSERT_EQ(Paper::apply(*doc, Paper::Field::Margin, "6px"), Paper::Result::Changed);
    auto page = doc->getPageManager().getSelected();
    ASSERT_TRUE(page);
    {
        DocumentUndo::ScopedInsensitive insensitive(doc.get());
        page->getRepr()->setAttribute("inkscape:margin", "1.234567891234567 2 3.000000000004 4");
        doc->ensureUpToDate();
    }
    auto const top = page->getMarginSide(BOX_TOP);
    auto const bottom = page->getMarginSide(BOX_BOTTOM);
    ASSERT_EQ(Paper::applyMarginSide(*doc, BOX_RIGHT, 15), Paper::Result::Changed);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_TOP), top);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), 7.5);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_BOTTOM), bottom);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_LEFT), 4);
}

TEST_F(PageInputTest, RejectedAndZeroInputsKeepTheOriginalDrawing)
{
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    for (auto field : {Paper::Field::Margin, Paper::Field::Bleed}) {
        for (auto text : {"", " ", "3mm garbage", "3 mm +", "1 2 3 4 5", "1,,2", ",2", "2,",
                          "1, ,2", "10 20 30 40pxq", "4.5mm 1deg", "3mm * 4pt", "5px / 0",
                          "1e900mm", "1e308in", "1e20px", "1e30%", "nan", "inf", "5px 2em", "0x10"}) {
            SCOPED_TRACE(text);
            EXPECT_EQ(Paper::apply(*doc, field, text), Paper::Result::Invalid);
        }
        for (auto text : {"0", "0 0px 0pt 0%", "3 mm - 3 mm"}) {
            EXPECT_EQ(Paper::apply(*doc, field, text), Paper::Result::Unchanged);
        }
    }
    EXPECT_EQ(Paper::applyMarginSide(*doc, BOX_TOP, 0.), Paper::Result::Unchanged);
    EXPECT_FALSE(doc->getPageManager().hasPages());
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(PageInputTest, OnePhysicalBleedScalesBothAxesAndUndoesAsOneEdit)
{
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    ASSERT_EQ(Paper::apply(*doc, Paper::Field::Bleed, "1/8 in"), Paper::Result::Changed);
    doc->ensureUpToDate();
    auto page = doc->getPageManager().getSelected();
    ASSERT_TRUE(page);
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_TOP), 4);
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_RIGHT), 6);
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_BOTTOM), 4);
    EXPECT_DOUBLE_EQ(page->getBleedSide(BOX_LEFT), 6);
    auto const saved = sp_repr_save_buf(doc->getReprDoc());
    auto const id = std::string(page->getId());
    auto const trim = page->getRect();
    auto const bleed = page->getBleed();
    EXPECT_EQ(Paper::apply(*doc, Paper::Field::Bleed, " 12px "), Paper::Result::Unchanged);
    EXPECT_EQ(Paper::apply(*doc, Paper::Field::Bleed, "2 3px 1/0"), Paper::Result::Invalid);
    EXPECT_EQ(page->getBleedSide(BOX_TOP), 4);
    EXPECT_EQ(saved, sp_repr_save_buf(doc->getReprDoc()));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(doc->getPageManager().hasPages());
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    // Redo can append the id after the other view attributes.
    ASSERT_EQ(doc->getPageManager().getPageCount(), 1);
    auto restored = doc->getPageManager().getSelected();
    ASSERT_TRUE(restored);
    EXPECT_EQ(std::string(restored->getId()), id);
    EXPECT_EQ(restored->getRect(), trim);
    EXPECT_EQ(restored->getBleed(), bleed);
    EXPECT_TRUE(restored->getMarginBox().isZero());
    EXPECT_DOUBLE_EQ(restored->getBleedSide(BOX_TOP), 4);
    EXPECT_DOUBLE_EQ(restored->getBleedSide(BOX_LEFT), 6);
}

TEST_F(PageInputTest, ShorthandAndAtomicSideEditsKeepPercentagesAndPrecision)
{
    auto edit = [&](char const *text) { return Paper::apply(*doc, Paper::Field::Margin, text); };
    ASSERT_EQ(edit("6px, 4, 9px"), Paper::Result::Changed);
    auto page = doc->getPageManager().getSelected();
    ASSERT_TRUE(page);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_TOP), 2);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), 2);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_BOTTOM), 3);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_LEFT), 2);
    EXPECT_EQ(Paper::applyMarginSide(*doc, BOX_RIGHT, 4), Paper::Result::Unchanged);
    ASSERT_EQ(edit("6px -2px"), Paper::Result::Changed);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_TOP), 2);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), -1);
    ASSERT_EQ(edit("6px - 2px"), Paper::Result::Changed);
    EXPECT_NEAR(page->getMarginSide(BOX_TOP), 4./3, 1e-8);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), 2);
    ASSERT_EQ(edit("3 mm + 1pt"), Paper::Result::Changed);
    EXPECT_NEAR(page->getMarginSide(BOX_LEFT), (3. * 96 / 25.4 + 96. / 72) / 2, 1e-8);
    auto const precise = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(edit(page->getMarginLabel().c_str()), Paper::Result::Unchanged);
    EXPECT_EQ(precise, sp_repr_save_buf(doc->getReprDoc()));
    ASSERT_EQ(edit("5% 4px 9px 8px"), Paper::Result::Changed);
    doc->ensureUpToDate();
    auto const original = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(edit("1mm 2mm 3mm wrong"), Paper::Result::Invalid);
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_EQ(page->getMarginBox().top().unit, SVGLength::PERCENT);
    DocumentUndo::resetKey(doc.get());
    ASSERT_EQ(Paper::applyMarginSide(*doc, BOX_RIGHT, 11), Paper::Result::Changed);
    EXPECT_EQ(page->getMarginBox().top().unit, SVGLength::PERCENT);
    EXPECT_NEAR(page->getMarginBox().top().value, 0.05, 1e-9);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_RIGHT), 5.5);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_BOTTOM), 3);
    EXPECT_DOUBLE_EQ(page->getMarginSide(BOX_LEFT), 4);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(original, sp_repr_save_buf(doc->getReprDoc()));
}

class MultiPageTest : public ::testing::Test {
public:
    static void SetUpTestCase() {
        if (!Inkscape::Application::exists()) Inkscape::Application::create(false);
    }

    void SetUp() override {
        constexpr auto docString = R"A(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg width="100mm" height="100mm" viewBox="0 0 100 100" version="1.1" id="svg1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns="http://www.w3.org/2000/svg">
  <defs>
    <view viewBox="0 0 100 100" id="luz"/>
    <view viewBox="-100 200 10 190" id="amity"/>
  </defs>
  <g inkscape:groupmode="layer" id="layer1" transform="translate(100, 100)">
    <rect id="rect1" x="-100" y="-100" width="50" height="50" fill="red"/>
    <rect id="rect2" x="-200" y="145" width="5" height="95" fill="green"/>
  </g>
</svg>)A"sv;
        doc = SPDocument::createNewDocFromMem(docString);

        ASSERT_TRUE(doc);
        ASSERT_TRUE(doc->getRoot());

        doc->ensureUpToDate();
    }

    std::unique_ptr<SPDocument> doc;
};

TEST_F(MultiPageTest, UndoRemovedInsetsRestoresGeometry)
{
    auto &pm = doc->getPageManager();
    auto page = pm.getPage(0);
    ASSERT_TRUE(page);
    pm.selectPage(page);
    {
        // The importer may materialize explicit zero sides. Exercise a
        // view where the attributes were absent before the first edit.
        DocumentUndo::ScopedInsensitive insensitive(doc.get());
        page->getRepr()->removeAttribute("inkscape:margin");
        page->getRepr()->removeAttribute("inkscape:bleed");
        doc->ensureUpToDate();
    }
    ASSERT_FALSE(page->getMarginBox() || page->getBleedBox());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::clearUndo(doc.get());
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const trim = page->getRect();
    auto const view = page->getDocumentRect();
    for (auto field : {Paper::Field::Margin, Paper::Field::Bleed}) {
        ASSERT_EQ(Paper::apply(*doc, field, "3mm"), Paper::Result::Changed);
        doc->ensureUpToDate();
        if (field == Paper::Field::Bleed) EXPECT_GT(page->getBleed().width(), trim.width());
        else EXPECT_LT(page->getDocumentMargin().width(), view.width());
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_EQ(page->getBleed(), trim);
        EXPECT_EQ(page->getDocumentMargin(), view);
    }
}

TEST_F(MultiPageTest, preserveId)
{
    auto &pm = doc->getPageManager();

    EXPECT_EQ(std::string(pm.getPage(0)->getId()), "luz");
    EXPECT_EQ(std::string(pm.getPage(1)->getId()), "amity");
}

TEST_F(MultiPageTest, doNotVacuum)
{
    doc->vacuumDocument();

    auto &pm = doc->getPageManager();

    ASSERT_EQ(pm.getPageCount(), 2);
    EXPECT_EQ(std::string(pm.getPage(0)->getId()), "luz");
    EXPECT_EQ(std::string(pm.getPage(1)->getId()), "amity");
}

TEST_F(MultiPageTest, copyDocument)
{
    auto copy = doc->copy();
    auto &pm = copy->getPageManager();

    EXPECT_EQ(std::string(pm.getPage(0)->getId()), "luz");
    EXPECT_EQ(std::string(pm.getPage(1)->getId()), "amity");
}

TEST_F(MultiPageTest, swapPages)
{
    auto &pm = doc->getPageManager();
    auto page1 = pm.getPage(0);
    auto page2 = pm.getPage(1);
    auto rect1 = cast<SPRect>(doc->getObjectById("rect1"));
    auto rect2 = cast<SPRect>(doc->getObjectById("rect2"));

    const double eps = 0.01;

    EXPECT_RECT_NEAR(page1->getRect(), Geom::Rect(0, 0, 100, 100), eps);
    EXPECT_RECT_NEAR(page2->getRect(), Geom::Rect(-100, 200, -90, 390), eps);
    EXPECT_RECT_NEAR(*rect1->geometricBounds(), Geom::Rect(-100, -100, -50, -50), eps);
    EXPECT_RECT_NEAR(*rect2->geometricBounds(), Geom::Rect(-200, 145, -195, 240), eps);
    EXPECT_TRUE(page1->itemOnPage(rect1));
    EXPECT_TRUE(page2->itemOnPage(rect2));
    EXPECT_TRUE(page1->isViewportPage());
    EXPECT_FALSE(page2->isViewportPage());

    page1->swapPage(page2, true);
    // This causes the viewport page to be resized if it's incorrectly positioned.
    doc->ensureUpToDate();

    EXPECT_RECT_NEAR(page1->getRect(), Geom::Rect(-100, 200, 0, 300), eps);
    EXPECT_RECT_NEAR(page2->getRect(), Geom::Rect(0, 0, 10, 190), eps);
    EXPECT_RECT_NEAR(*rect1->geometricBounds(), Geom::Rect(-200, 100, -150, 150), eps);
    EXPECT_RECT_NEAR(*rect2->geometricBounds(), Geom::Rect(-100, -55, -95, 40), eps);
    EXPECT_FALSE(page1->isViewportPage());
    EXPECT_TRUE(page2->isViewportPage());
    
    page1->swapPage(page2, true);
    doc->ensureUpToDate();

    EXPECT_RECT_NEAR(page1->getRect(), Geom::Rect(0, 0, 100, 100), eps);
    EXPECT_RECT_NEAR(page2->getRect(), Geom::Rect(-100, 200, -90, 390), eps);
    EXPECT_RECT_NEAR(*rect1->geometricBounds(), Geom::Rect(-100, -100, -50, -50), eps);
    EXPECT_RECT_NEAR(*rect2->geometricBounds(), Geom::Rect(-200, 145, -195, 240), eps);
    EXPECT_TRUE(page1->isViewportPage());
    EXPECT_FALSE(page2->isViewportPage());
}

class OldPageTest : public ::testing::Test {
public:
    static void SetUpTestCase() {
        if (!Inkscape::Application::exists()) Inkscape::Application::create(false);
    }

    void SetUp() override {
        constexpr auto docString = R"A(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg width="100mm" height="100mm" viewBox="0 0 100 100" version="1.1" id="svg1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns="http://www.w3.org/2000/svg" inkscape:version="1.4">
  <sodipodi:namedview id="nv1">
    <inkscape:page x="0" y="0" width="100" height="100" id="willow"/>
    <inkscape:page x="-100" y="200" width="10" height="190" id="gus"/>
  </sodipodi:namedview>
  <g inkscape:groupmode="layer" id="layer1" transform="translate(100, 100)">
    <rect id="rect1" x="-100" y="-100" width="50" height="50" fill="red"/>
    <rect id="rect2" x="-200" y="145" width="5" height="95" fill="green"/>
  </g>
</svg>)A"sv;
        doc = SPDocument::createNewDocFromMem(docString);

        ASSERT_TRUE(doc);
        ASSERT_TRUE(doc->getRoot());
    }

    std::unique_ptr<SPDocument> doc;
};

TEST_F(OldPageTest, oldPagesTransitioned)
{
    doc->ensureUpToDate();

    auto &pm = doc->getPageManager();
    // Pages transformed
    ASSERT_EQ(pm.getPageCount(), 2);
    ASSERT_EQ(doc->getNamedView()->children.size(), 0);

    EXPECT_EQ(std::string(pm.getPage(0)->getId()), "willow");
    EXPECT_EQ(std::string(pm.getPage(1)->getId()), "gus");
}
