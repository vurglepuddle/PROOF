// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * SPGroup test
 *//*
 * Authors: see git history
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL version 2 or later, read the file 'COPYING' for more information
 */

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include <2geom/pathvector.h>

#include "document.h"
#include "inkscape.h"
#include "libnrtype/Layout-TNG.h"
#include "object/sp-item.h"
#include "object/sp-text.h"
#include "style.h"
#include "svg/svg.h"

using namespace Inkscape;
using namespace std::literals;

class SPItemTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        // setup hidden dependency
        Application::create(false);
    }
};

TEST_F(SPItemTest, getClipPathVector)
{
    constexpr auto svg = R"""(<?xml version="1.0"?>
<svg width="100" height="100">
  <defs id="defs1">
    <clipPath clipPathUnits="userSpaceOnUse" id="clipPath1">
      <rect id="cliprect1" width="34.33456" height="33.829079" x="13.165109" y="13.165109" transform="translate(10,10)" />
    </clipPath>
    <clipPath clipPathUnits="userSpaceOnUse" id="clipPath2">
      <rect id="cliprect2" width="33.794209" height="33.794209" x="0" y="0" transform="translate(10,10)" />
    </clipPath>
    <clipPath clipPathUnits="userSpaceOnUse" id="clipPath3">
      <rect id="cliprect3" width="30.837675" height="30.837675" x="0" y="0" transform="translate(10,10)" />
    </clipPath>
  </defs>
  <g id="group1" transform="translate(10,10)" clip-path="url(#clipPath1)">
    <g id="group2" transform="translate(10,10)" clip-path="url(#clipPath2)">
      <rect id="rect1" x="0" y="0" width="50" height="50" clip-path="url(#clipPath3)" style="fill: blue" />
    </g>
  </g>
  <g id="group3" transform="translate(-10,-10)" clip-path="url(#clipPath1)">
    <rect id="rect2" x="0" y="0" width="50" height="50" style="fill: red" />
  </g>
</svg>)"""sv;

    auto doc = SPDocument::createNewDocFromMem(svg);

    // This has to be run or all the path vectors are empty.
    doc->ensureUpToDate();

    // Item with no clip.
    auto no_item = cast<SPItem>(doc->getObjectById("rect2"));
    ASSERT_FALSE(no_item->getClipPathVector().has_value());
    
    auto parent = cast<SPItem>(doc->getObjectById("group3"));
    auto pathv1 = no_item->getClipPathVector(parent);
    auto pathv2 = parent->getClipPathVector();
    ASSERT_FALSE(pathv1->empty());
    ASSERT_FALSE(pathv2->empty());
    ASSERT_EQ(sp_svg_write_path(*pathv1), sp_svg_write_path(*pathv2));

    auto r_item = cast<SPItem>(doc->getObjectById("rect1"));
    auto pathv3 = r_item->getClipPathVector();
    ASSERT_EQ(sp_svg_write_path(*pathv3), "M 10,10 H 40.837675 V 40.837675 H 10 Z");

    auto r_parent = cast<SPItem>(doc->getObjectById("group1"));
    auto pathv4 = r_item->getClipPathVector(r_parent);
    ASSERT_EQ(sp_svg_write_path(*pathv4), "M 13.16601563,13.16601563 V 40.83789062 H 40.83789062 V 13.16601563 Z");
}

// An <svg> in another has a place, a size and a view box, which count where its parent is measured.
TEST_F(SPItemTest, DrawingInsideADrawingIsMeasuredWhereItStands)
{
    auto doc = SPDocument::createNewDocFromMem(R"""(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200">
        <g id="group"><svg id="inner" x="20" y="10" width="60" height="40" viewBox="0 0 30 20"><rect id="r" width="10" height="5"/></svg></g>
        <use id="clone" href="#inner" x="100"/></svg>)""");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const bounds = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id))->geometricBounds(); };
    EXPECT_EQ(bounds("group"), Geom::OptRect(Geom::Rect(20, 10, 40, 20)));
    EXPECT_EQ(bounds("clone"), Geom::OptRect(Geom::Rect(120, 10, 140, 20)));
}

// The lines under and through type are found the same way for the canvas, print and outlines.
TEST_F(SPItemTest, LinesOfUnderlinedType)
{
    auto doc = SPDocument::createNewDocFromMem(R"""(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200">
        <text id="plain" x="10" y="50" font-size="20">nnnn</text>
        <text id="under" x="10" y="50" font-size="20" text-decoration="underline">nnnn</text>
        <text id="own" x="10" y="50" font-size="20" fill="#00ff00" style="text-decoration:line-through #ff0000">nnnn</text>
        <text id="part" x="10" y="50" font-size="20" text-decoration="underline" fill="#0000ff">nn<tspan fill="#ff0000">nn</tspan></text>
        </svg>)""");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const text = [&](char const *id) { return cast<SPText>(doc->getObjectById(id)); };
    auto const colour = [](SPStyle const &style) { return Text::Layout::decorationStyle(style)->fill.getColor().toRGBA(); };

    EXPECT_TRUE(text("plain")->layout.decoration(0).under.empty());
    auto const under = text("under")->layout.decoration(0);
    EXPECT_TRUE(under.over.empty());
    auto const line = under.under.boundsFast();
    auto const letters = text("under")->geometricBounds();
    ASSERT_TRUE(line && letters);
    EXPECT_GT(line->top(), 50);          // Under the baseline,
    EXPECT_NEAR(line->left(), 10, 1e-6); // from where the type starts
    EXPECT_GE(line->right(), letters->right() - 0.5); // to its end.
    EXPECT_GE(text("under")->visualBounds()->bottom(), line->bottom());
    EXPECT_EQ(text("under")->geometricBounds(), text("plain")->geometricBounds());

    auto const own = text("own")->layout.decoration(0);
    EXPECT_TRUE(own.under.empty());
    ASSERT_FALSE(own.over.empty());
    EXPECT_LT(own.over.boundsFast()->bottom(), 50);
    EXPECT_EQ(colour(*text("own")->style), 0xff0000ffu);

    // One line under it all, in the paint of the text it was set for.
    EXPECT_FALSE(text("part")->layout.decoration(1).under.empty());
    auto const word = text("part")->firstChild()->getNext();
    EXPECT_EQ(colour(*word->style), 0x0000ffffu);
}

// What a clip lets through is what the canvas shows, whatever the clip is made of.
TEST_F(SPItemTest, ClipLetsThroughWhatShows)
{
    struct Case
    {
        std::string clip;
        std::vector<Geom::Point> inside, outside;
    };
    constexpr auto RING = "M10 10H70V70H10Z M25 25H55V55H25Z";
    auto const ring = std::string("<path d='") + RING + "'";
    std::map<std::string, Case> const cases{
        {"clone", {"<use href='#leaf' x='30' y='40' transform='scale(.5)'/>", {{16, 21}, {34, 34}}, {{5, 5}, {36, 36}}}},
        {"clone of a clone", {"<use href='#leaf2' x='10' y='10'/>", {{31, 26}, {69, 54}}, {{29, 26}, {5, 5}}}},
        {"clone in a group", {"<g transform='translate(20 0)'><use href='#leaf' y='40'/></g>", {{21, 41}, {59, 69}}, {{10, 50}, {21, 39}}}},
        {"symbol", {"<use href='#sym' x='20' y='20' width='60' height='60'/>", {{50, 50}, {22, 21}}, {{21, 79}, {5, 1}}}},
        {"opposite ways", {"<path d='M10 10H60V60H10Z'/><path d='M40 40V90H90V40Z'/>", {{20, 20}, {50, 50}, {80, 80}}, {{80, 20}}}},
        {"hole", {ring + " clip-rule='evenodd'/>", {{15, 15}}, {{40, 40}}}},
        {"no hole", {ring + "/>", {{15, 15}, {40, 40}}, {{80, 80}}}},
        {"hole in a group", {"<g>" + ring + " clip-rule='evenodd'/></g>", {{15, 15}}, {{40, 40}}}},
        {"hole filled", {ring + " clip-rule='evenodd'/><path d='M20 35H95V45H20Z'/>", {{15, 15}, {40, 40}, {90, 40}}, {{40, 30}, {90, 30}}}},
        {"hidden", {"<path d='M10 10H50V50H10Z'/><path d='M50 50H90V90H50Z' style='display:none'/>", {{20, 20}}, {{70, 70}}}},
        {"own clip", {"<path d='M10 10H90V90H10Z' clip-path='url(#half)'/>", {{20, 20}, {12, 80}}, {{80, 80}}}},
        {"group's clip", {"<g clip-path='url(#half)'><path d='M10 10H90V90H10Z'/><path d='M0 0H5V5H0Z'/></g>", {{20, 20}, {2, 2}}, {{80, 80}}}},
        {"nothing", {"", {}, {{20, 20}, {80, 80}}}},
        {"only hidden", {"<path d='M10 10H50V50H10Z' display='none'/>", {}, {{20, 20}, {80, 80}}}},
    };
    std::string svg = R"""(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100"><defs>
        <path id="leaf" d="M0 0H40V30H0Z"/><use id="leaf2" href="#leaf" x="20" y="15"/>
        <symbol id="sym" viewBox="0 0 10 10"><path d="M0 0H10L5 10Z"/></symbol>
        <clipPath id="half"><path d="M0 0H100L0 100Z"/></clipPath>
        <clipPath id="box" clipPathUnits="objectBoundingBox"><path d="M.2 .2H.8V.6H.2Z"/></clipPath>)""";
    int n = 0;
    for (auto const &[name, c] : cases) svg += "<clipPath id='c" + std::to_string(n++) + "'>" + c.clip + "</clipPath>";
    svg += "</defs>";
    for (int i = 0; i < n; ++i) {
        svg += "<rect id='r" + std::to_string(i) + "' width='100' height='100' clip-path='url(#c" + std::to_string(i) + ")'/>";
    }
    svg += "<rect id='boxed' x='100' y='50' width='50' height='20' clip-path='url(#box)'/></svg>";

    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const shows = [&](std::string const &id, Geom::Point const &p) {
        auto const clip = cast<SPItem>(doc->getObjectById(id))->getClipPathVector();
        return clip && clip->winding(p) != 0;
    };
    n = 0;
    for (auto const &[name, c] : cases) {
        auto const id = "r" + std::to_string(n++);
        for (auto const &p : c.inside) EXPECT_TRUE(shows(id, p)) << name << " " << p;
        for (auto const &p : c.outside) EXPECT_FALSE(shows(id, p)) << name << " " << p;
    }
    EXPECT_TRUE(shows("boxed", {111, 55}) && shows("boxed", {139, 61}));
    EXPECT_FALSE(shows("boxed", {109, 55}) || shows("boxed", {120, 63}) || shows("boxed", {.5, .5}));
}
