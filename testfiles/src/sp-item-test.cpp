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

#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <2geom/pathvector.h>

#include "document.h"
#include "inkscape.h"
#include "libnrtype/Layout-TNG.h"
#include "libnrtype/text-paint.h"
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

TEST_F(SPItemTest, CurvedLinesFollowUniformBaselineShift)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"""(<svg xmlns="http://www.w3.org/2000/svg"
        xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="100" font-size="24" text-anchor="middle">
        <defs><path id="arc" d="M20 76 C100 8 220 8 300 76"/></defs>
        <text id="plain"><textPath xlink:href="#arc" startOffset="50%"><tspan
            text-decoration="underline line-through">HHHHHH</tspan></textPath></text>
        <text id="raised"><textPath xlink:href="#arc" startOffset="50%"><tspan
            baseline-shift="2px" text-decoration="underline line-through">HHHHHH</tspan></textPath></text>
        <text id="lowered"><textPath xlink:href="#arc" startOffset="50%"><tspan
            baseline-shift="-2px" text-decoration="underline line-through">HHHHHH</tspan></textPath></text>
        <text id="moved"><textPath xlink:href="#arc" startOffset="50%"><tspan
            dy="3" baseline-shift="2px" text-decoration="underline">HHHHHH</tspan></textPath></text>
        <text id="super"><textPath xlink:href="#arc" startOffset="50%"><tspan
            baseline-shift="super" text-decoration="underline">HHHHHH</tspan></textPath></text>
        </svg>)"""));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const lines = [&](char const *id) { return cast<SPText>(doc->getObjectById(id))->layout.decoration(0); };
    auto const plain = lines("plain");
    auto const raised = lines("raised");
    auto const lowered = lines("lowered");
    // The normal is vertical at the apex. Check actual outlines against the
    // same font's unshifted lines, independent of its decoration metrics.
    auto const check = [](Geom::PathVector const &normal, Geom::PathVector const &higher, Geom::PathVector const &lower) {
        auto const base = normal.boundsExact();
        auto const up = higher.boundsExact();
        auto const down = lower.boundsExact();
        ASSERT_TRUE(base);
        ASSERT_TRUE(up);
        ASSERT_TRUE(down);
        EXPECT_NEAR(up->top(), base->top() - 2, 0.03);
        EXPECT_NEAR(down->top(), base->top() + 2, 0.03);
        // At the ends the normals also have a horizontal component.
        EXPECT_LT(up->left(), base->left());
        EXPECT_GT(down->left(), base->left());
    };
    check(plain.under, raised.under, lowered.under);
    check(plain.over, raised.over, lowered.over);
    EXPECT_TRUE(lines("moved").under.empty());
    EXPECT_TRUE(lines("super").under.empty());
}

TEST_F(SPItemTest, PathLinesMeetAtASingleBend)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"""(<svg xmlns="http://www.w3.org/2000/svg"
        xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="100" font-size="24">
        <defs>
            <path id="bend" d="M20 76 L160 25 L300 76"/>
            <path id="reverse" d="M300 76 L160 25 L20 76"/>
            <path id="hairpin" d="M20 76 L160 25 L21 76"/>
            <path id="right" d="M40 100 H200 V260"/>
        </defs>
        <text id="forward" text-anchor="middle" text-decoration="underline line-through"><textPath
            xlink:href="#bend" startOffset="50%">HHHHHH</textPath></text>
        <text id="backward" text-anchor="middle" text-decoration="underline line-through"><textPath
            xlink:href="#reverse" startOffset="50%">HHHHHH</textPath></text>
        <text id="before" text-decoration="underline"><textPath xlink:href="#bend">HH</textPath></text>
        <text id="after" text-decoration="underline"><textPath xlink:href="#bend" startOffset="180">HH</textPath></text>
        <text id="short" text-decoration="underline"><textPath xlink:href="#bend" startOffset="148.95">HH</textPath></text>
        <text id="both" text-anchor="middle" text-decoration="underline"><textPath
            xlink:href="#right" startOffset="160"><tspan baseline-shift="36px">HHHHHHH</tspan></textPath></text>
        <text id="turn" text-anchor="middle" text-decoration="underline"><textPath
            xlink:href="#hairpin" startOffset="50%">HHHHHH</textPath></text>
        <text id="rotated" text-anchor="middle" rotate="20" text-decoration="underline"><textPath
            xlink:href="#bend" startOffset="50%">HHHHHH</textPath></text>
        </svg>)"""));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const lines = [&](char const *id) { return cast<SPText>(doc->getObjectById(id))->layout.decoration(0); };
    // Each leg is 149 px long. Both edges must maintain their perpendicular
    // distance from each leg all the way to their common join.
    auto const check = [](Geom::PathVector const &line, double direction, double side) {
        ASSERT_EQ(line.size(), 1u);
        auto const &p = line.front();
        ASSERT_TRUE(p.closed());
        ASSERT_EQ(p.size_open(), 5u);
        Geom::Point const corner(160, 25);
        auto const in = Geom::Point(51, direction * 140) / 149;
        auto const out = Geom::Point(-51, direction * 140) / 149;
        auto const edge = [&](Geom::Point a, Geom::Point b, Geom::Point c) {
            auto const offset = Geom::dot(in, a - corner);
            EXPECT_NEAR(Geom::dot(in, b - corner), offset, 1e-6);
            EXPECT_NEAR(Geom::dot(out, b - corner), offset, 1e-6);
            EXPECT_NEAR(Geom::dot(out, c - corner), offset, 1e-6);
        };
        edge(p.initialPoint(), p[0].finalPoint(), p[1].finalPoint());
        edge(p[4].finalPoint(), p[3].finalPoint(), p[2].finalPoint());
        auto const middle = (p[0].finalPoint() + p[3].finalPoint()) / 2;
        EXPECT_GT(side * direction * (middle.y() - corner.y()), 0);
        EXPECT_EQ(p.winding(middle), 1);
    };
    auto const forward = lines("forward");
    auto const backward = lines("backward");
    check(forward.under, 1, 1);
    check(forward.over, 1, -1);
    check(backward.under, -1, 1);
    check(backward.over, -1, -1);
    auto const before = lines("before").under.boundsExact();
    auto const after = lines("after").under.boundsExact();
    ASSERT_TRUE(before && after);
    EXPECT_LT(before->right(), 160);
    EXPECT_GT(after->left(), 160);
    EXPECT_TRUE(lines("short").under.empty()); // The join would reach back past the cap.
    EXPECT_TRUE(lines("both").under.empty()); // The shifted letter centre follows the chord across the join.
    EXPECT_TRUE(lines("turn").under.empty());
    EXPECT_TRUE(lines("rotated").under.empty());
}

TEST_F(SPItemTest, InheritedLinesMeetAcrossAColourChangeAtABend)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"""(<svg xmlns="http://www.w3.org/2000/svg"
        xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="100" font-size="24" text-anchor="middle">
        <defs>
            <path id="bend" d="M20 76 L160 25 L300 76"/>
            <path id="reverse" d="M300 76 L160 25 L20 76"/>
        </defs>
        <text id="whole" text-decoration="underline line-through"><textPath
            xlink:href="#bend" startOffset="50%">HHHHHH</textPath></text>
        <text id="split" text-decoration="underline line-through"><textPath
            xlink:href="#bend" startOffset="50%">HHH<tspan fill="#06c">HHH</tspan></textPath></text>
        <text id="back" text-decoration="underline line-through"><textPath
            xlink:href="#reverse" startOffset="50%">HHH<tspan fill="#06c">HHH</tspan></textPath></text>
        <text id="separate"><textPath xlink:href="#bend" startOffset="50%"><tspan
            style="text-decoration:line-through #c00">HHH</tspan><tspan
            style="text-decoration:line-through #06c">HHH</tspan></textPath></text>
        <text id="overlap"><textPath xlink:href="#bend" startOffset="50%"><tspan
            style="text-decoration:underline #c00">HHH</tspan><tspan
            style="text-decoration:underline #06c">HHH</tspan></textPath></text>
        <text id="reverse-gap"><textPath xlink:href="#reverse" startOffset="50%"><tspan
            style="text-decoration:underline #c00">HHH</tspan><tspan
            style="text-decoration:underline #06c">HHH</tspan></textPath></text>
        <text id="hidden" text-decoration="line-through"><textPath xlink:href="#bend"
            startOffset="50%">HHH<tspan visibility="hidden">HHH</tspan></textPath></text>
        </svg>)"""));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const layout = [&](char const *id) -> Text::Layout const & {
        return cast<SPText>(doc->getObjectById(id))->layout;
    };
    // Equal advances put the colour change at x=160. A pair of square ends
    // overlaps on the inside of the turn and leaves a gap on the outside.
    auto const whole = layout("whole").decoration(0);
    auto const meet = [](Geom::PathVector const &left, Geom::PathVector const &right) {
        auto const l = left.boundsExact(), r = right.boundsExact();
        ASSERT_TRUE(l && r);
        EXPECT_NEAR(l->right(), 160, 1e-6);
        EXPECT_NEAR(r->left(), 160, 1e-6);
    };
    for (auto id : {"split", "back"}) {
        SCOPED_TRACE(id);
        auto const &text = layout(id);
        ASSERT_EQ(text.spans().size(), 2u);
        bool const reverse = id == "back"sv;
        auto const left = text.decoration(reverse ? 1 : 0);
        auto const right = text.decoration(reverse ? 0 : 1);
        meet(left.under, right.under);
        meet(left.over, right.over);
        if (!reverse) {
            ASSERT_EQ(whole.over.size(), 1u);
            ASSERT_FALSE(left.over.empty() || right.over.empty());
            auto const joint = whole.over.front()[0].finalPoint();
            EXPECT_LT(Geom::distance(left.over.front()[0].finalPoint(), joint), 1e-6);
            EXPECT_LT(Geom::distance(right.over.front().initialPoint(), joint), 1e-6);
        }
    }
    // Different lines and hidden neighbours retain independent flat caps.
    for (auto id : {"separate", "hidden"}) {
        auto const end = layout(id).decoration(0).over.boundsExact();
        ASSERT_TRUE(end);
        EXPECT_LT(end->right(), 160);
    }
    auto const start = layout("separate").decoration(1).over.boundsExact();
    ASSERT_TRUE(start);
    EXPECT_GT(start->left(), 160);
    for (auto id : {"separate", "reverse-gap"}) {
        SCOPED_TRACE(id);
        EXPECT_TRUE(Text::path_decoration_gap(layout(id), 0));
        EXPECT_FALSE(Text::path_decoration_gap(layout(id), 1));
    }
    auto const inside = layout("overlap").decoration(0).under.boundsExact();
    ASSERT_TRUE(inside);
    EXPECT_GT(inside->right(), 160);
    for (auto id : {"overlap", "hidden", "split", "back", "whole"}) {
        SCOPED_TRACE(id);
        EXPECT_FALSE(Text::path_decoration_gap(layout(id), 0));
    }
}

TEST_F(SPItemTest, FractionalBendKeepsBothIndependentLines)
{
    // Neither leg has an integral length. At the midpoint a float
    // advance can cut a tiny sliver from the other leg.
    std::string_view const svg = R"(<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
        width="1500" height="500" font-size="78" font-weight="bold" text-anchor="middle">
        <defs><path id="bend" d="M1016 429 L1218 350 L1420 429"/></defs>
        <text id="split"><textPath xlink:href="#bend" startOffset="50%"><tspan
            style="text-decoration:line-through #c00">HHH</tspan><tspan
            style="text-decoration:line-through #06c">HHH</tspan></textPath></text>
        </svg>)";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const *text = cast<SPText>(doc->getObjectById("split"));
    ASSERT_TRUE(text);
    auto const &layout = text->layout;
    ASSERT_EQ(layout.spans().size(), 2u);
    for (unsigned i : {0u, 1u}) {
        SCOPED_TRACE(i);
        auto const &span = layout.spans()[i];
        EXPECT_EQ(layout.decoration(i).over.size(), 1u) << span.x_start << " to " << span.x_end;
    }
    EXPECT_TRUE(Text::path_decoration_gap(layout, 0));
}

TEST_F(SPItemTest, DecorationsUseOnlyTheOccupiedBend)
{
    // Fractional lengths throughout. The text reaches neither of the
    // other bends. On the short middle leg it crosses two at once.
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(<svg xmlns="http://www.w3.org/2000/svg"
        xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="160" font-size="24" text-anchor="middle">
        <defs>
            <path id="forward" d="M10 77 L54 66 L160 25 L266 66 L310 77"/>
            <path id="reverse" d="M310 77 L266 66 L160 25 L54 66 L10 77"/>
            <path id="two" d="M20 76 L150 25 H170 L300 76"/>
        </defs>
        <text id="separate"><textPath xlink:href="#forward" startOffset="50%"><tspan
            style="text-decoration:line-through #c00">HHH</tspan><tspan
            style="text-decoration:line-through #06c">HHH</tspan></textPath></text>
        <text id="inside"><textPath xlink:href="#forward" startOffset="50%"><tspan
            style="text-decoration:underline #c00">HHH</tspan><tspan
            style="text-decoration:underline #06c">HHH</tspan></textPath></text>
        <text id="back"><textPath xlink:href="#reverse" startOffset="50%"><tspan
            style="text-decoration:underline #c00">HHH</tspan><tspan
            style="text-decoration:underline #06c">HHH</tspan></textPath></text>
        <text id="shared" text-decoration="underline line-through"><textPath
            xlink:href="#forward" startOffset="50%">HHH<tspan fill="#06c">HHH</tspan></textPath></text>
        <text id="multiple" text-decoration="line-through"><textPath
            xlink:href="#two" startOffset="50%">HHHHHH</textPath></text>
        </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const layout = [&](char const *id) -> Text::Layout const & {
        return cast<SPText>(doc->getObjectById(id))->layout;
    };
    EXPECT_TRUE(Text::path_decoration_gap(layout("separate"), 0));
    EXPECT_TRUE(Text::path_decoration_gap(layout("back"), 0));
    EXPECT_FALSE(Text::path_decoration_gap(layout("inside"), 0));
    EXPECT_FALSE(Text::path_decoration_gap(layout("shared"), 0));
    auto const left = layout("shared").decoration(0);
    auto const right = layout("shared").decoration(1);
    auto const joined = [](Geom::PathVector const &a, Geom::PathVector const &b) {
        auto const first = a.boundsExact(), second = b.boundsExact();
        ASSERT_TRUE(first && second);
        EXPECT_NEAR(first->right(), 160, 1e-6);
        EXPECT_NEAR(second->left(), 160, 1e-6);
    };
    joined(left.under, right.under);
    joined(left.over, right.over);
    EXPECT_FALSE(Text::missing_path_decoration(layout("multiple"), 0));
    auto const multiple = layout("multiple").decoration(0).over;
    ASSERT_EQ(multiple.size(), 1u);
    ASSERT_EQ(multiple.front().size_open(), 7u);
    EXPECT_NEAR(multiple.front()[0].finalPoint().y(), multiple.front()[1].finalPoint().y(), 1e-6);
}

TEST_F(SPItemTest, DecorationsCrossSeveralBendsWithoutBridgingIndependentRuns)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"(<svg xmlns="http://www.w3.org/2000/svg"
        xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="160" font-size="24" text-anchor="middle">
        <defs>
            <path id="three" d="M20 62 H136 L160 44 L184 62 H300"/>
            <path id="reverse" d="M300 62 H184 L160 44 L136 62 H20"/>
            <path id="narrow" d="M20 76 L159.9 25 H160.1 L300 76"/>
            <path id="turn" d="M20 50 H170 L150 40 H300"/>
        </defs>
        <text id="whole" text-decoration="underline line-through"><textPath
            xlink:href="#three" startOffset="50%">HHHHHH</textPath></text>
        <text id="shared" text-decoration="underline line-through"><textPath
            xlink:href="#three" startOffset="50%">HHH<tspan fill="#06c">HHH</tspan></textPath></text>
        <text id="separate"><textPath xlink:href="#three" startOffset="50%"><tspan
            style="text-decoration:line-through #c00">HHH</tspan><tspan
            style="text-decoration:line-through #06c">HHH</tspan></textPath></text>
        <text id="inside"><textPath xlink:href="#reverse" startOffset="50%"><tspan
            style="text-decoration:line-through #c00">HHH</tspan><tspan
            style="text-decoration:line-through #06c">HHH</tspan></textPath></text>
        <text id="short" text-decoration="line-through"><textPath
            xlink:href="#narrow" startOffset="50%">HHHHHH</textPath></text>
        <text id="backtrack" text-decoration="line-through"><textPath
            xlink:href="#turn" startOffset="50%">HHHHHH</textPath></text>
        </svg>)"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const layout = [&](char const *id) -> Text::Layout const & {
        return cast<SPText>(doc->getObjectById(id))->layout;
    };
    auto const whole = layout("whole").decoration(0);
    auto const left = layout("shared").decoration(0);
    auto const right = layout("shared").decoration(1);
    auto const check = [](Geom::PathVector const &all, Geom::PathVector const &a, Geom::PathVector const &b) {
        ASSERT_EQ(all.size(), 1u);
        ASSERT_EQ(a.size(), 1u);
        ASSERT_EQ(b.size(), 1u);
        auto const &p = all.front(), &l = a.front(), &r = b.front();
        ASSERT_EQ(p.size_open(), 9u);
        ASSERT_EQ(l.size_open(), 5u);
        ASSERT_EQ(r.size_open(), 5u);
        // The inherited line meets at the same two points as the unbroken outline.
        EXPECT_NEAR(Geom::distance(p[1].finalPoint(), l[1].finalPoint()), 0., 1e-6);
        EXPECT_NEAR(Geom::distance(p[1].finalPoint(), r.initialPoint()), 0., 1e-6);
        EXPECT_NEAR(Geom::distance(p[6].finalPoint(), l[2].finalPoint()), 0., 1e-6);
        EXPECT_NEAR(Geom::distance(p[6].finalPoint(), r[4].finalPoint()), 0., 1e-6);
        // The first edge keeps its perpendicular offset across every joint.
        auto const offset = p.initialPoint().y() - 62;
        for (auto const &q : {p[0].finalPoint(), p[1].finalPoint()}) {
            EXPECT_NEAR(Geom::dot(q - Geom::Point(160, 44), Geom::Point(.6, .8)), offset, 1e-6);
        }
        for (auto const &q : {p[1].finalPoint(), p[2].finalPoint()}) {
            EXPECT_NEAR(Geom::dot(q - Geom::Point(160, 44), Geom::Point(-.6, .8)), offset, 1e-6);
        }
        EXPECT_NEAR(p[2].finalPoint().y(), 62 + offset, 1e-6);
        EXPECT_EQ(p.winding((p[1].finalPoint() + p[6].finalPoint()) / 2), 1);
    };
    check(whole.under, left.under, right.under);
    check(whole.over, left.over, right.over);
    for (auto id : {"separate", "shared", "inside"}) {
        SCOPED_TRACE(id);
        EXPECT_FALSE(Text::missing_path_decoration(layout(id), 0));
        EXPECT_FALSE(Text::missing_path_decoration(layout(id), 1));
        EXPECT_EQ(Text::path_decoration_gap(layout(id), 0), id == "separate"sv);
    }
    for (auto id : {"short", "backtrack"}) {
        SCOPED_TRACE(id);
        EXPECT_TRUE(Text::missing_path_decoration(layout(id), 0));
        EXPECT_FALSE(Text::path_decoration_gap(layout(id), 0));
    }
}

TEST_F(SPItemTest, InheritedDecorationKeepsBothEndsOfAMiddleRun)
{
    // Size the horizontal leg for the active font. Both changes of
    // letter colour must fall on corners, without relying on a font name.
    auto make = [](double middle) {
        std::string const svg = R"(<svg xmlns="http://www.w3.org/2000/svg"
            xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="140" font-size="24" text-anchor="middle">
            <defs><path id="p" d="M10 85 l80 -60 h)" + std::to_string(middle) + R"( l80 60"/></defs>
            <text id="whole" text-decoration="underline line-through"><textPath
                xlink:href="#p" startOffset="50%">HHHHHHHHH</textPath></text>
            <text id="split" text-decoration="underline line-through"><textPath
                xlink:href="#p" startOffset="50%">HHH<tspan fill="#06c">HHH</tspan><tspan fill="#3a0">HHH</tspan></textPath></text>
            <text id="separate"><textPath xlink:href="#p" startOffset="50%"><tspan
                style="text-decoration:line-through #c00">HHH</tspan><tspan
                style="text-decoration:line-through #c00">HHH</tspan><tspan
                style="text-decoration:line-through #c00">HHH</tspan></textPath></text>
            </svg>)";
        auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
        if (doc) doc->ensureUpToDate();
        return doc;
    };
    auto probe = make(60);
    ASSERT_TRUE(probe);
    auto const &spans = cast<SPText>(probe->getObjectById("split"))->layout.spans();
    ASSERT_EQ(spans.size(), 3u);
    auto doc = make(spans[1].x_end - spans[1].x_start);
    ASSERT_TRUE(doc);
    auto const &split = cast<SPText>(doc->getObjectById("split"))->layout;
    auto const &separate = cast<SPText>(doc->getObjectById("separate"))->layout;
    auto const whole = cast<SPText>(doc->getObjectById("whole"))->layout.decoration(0);
    ASSERT_EQ(split.spans().size(), 3u);
    ASSERT_EQ(separate.spans().size(), 3u);
    auto check = [](Geom::PathVector const &single, Geom::PathVector const &part, unsigned leg) {
        ASSERT_EQ(single.size(), 1u);
        ASSERT_EQ(part.size(), 1u);
        auto const &outline = single.front();
        auto const &piece = part.front();
        ASSERT_EQ(outline.size_open(), 7u);
        ASSERT_EQ(piece.size_open(), 3u);
        // The two long edges end on exactly the same miters as the
        // single-colour decoration, on both sides of the middle run.
        for (auto [i, j] : {std::pair{0u, leg}, std::pair{2u, 6u - leg}}) {
            EXPECT_NEAR(Geom::distance(piece[i].initialPoint(), outline[j].initialPoint()), 0., 1e-4);
            EXPECT_NEAR(Geom::distance(piece[i].finalPoint(), outline[j].finalPoint()), 0., 1e-4);
        }
    };
    for (unsigned i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        auto const part = split.decoration(i);
        check(whole.under, part.under, i);
        check(whole.over, part.over, i);
        EXPECT_FALSE(Text::path_decoration_gap(split, i));
        EXPECT_EQ(Text::path_decoration_gap(separate, i), i < 2);
    }
}

TEST_F(SPItemTest, DecorationBendsAllowLargeCoordinatesAndRedundantNodes)
{
    struct Example {
        std::string d;
        double middle;
        std::string size = "24";
    };
    for (auto const &example : std::array{
             Example{"M5010 77 L5054 66 L5160 25 L5266 66 L5310 77", 5160},
             Example{"M10 77 L5054 66 L5160 25 L5266 66 L10310 77", 5160},
             // These sizes leave the fitted cap fractions of a unit
             // beyond the joint when its position is stored as a float.
             Example{"M10 77 L5054 66 L5160 25 L5266 66 L10310 77", 5160, "24.001"},
             Example{"M10 77 L5054 66 L5160 25 L5266 66 L10310 77", 5160, "20"},
             Example{"M40 85 L80 85 L140 40 L160 25 L180 40 L240 85 L280 85", 160},
             Example{"M40 85 L80 85 L80 85 L160 25 L240 85 L280 85", 160}}) {
        SCOPED_TRACE(example.d + " at " + example.size);
        std::string const svg = R"(<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
            width="11000" height="100" font-size=")" + example.size + R"(" text-anchor="middle">
            <defs><path id="p" d=")" + example.d + R"("/></defs>
            <text id="gap"><textPath xlink:href="#p" startOffset="50%"><tspan
                style="text-decoration:line-through #c00">HHH</tspan><tspan
                style="text-decoration:line-through #06c">HHH</tspan></textPath></text>
            <text id="whole" text-decoration="underline"><textPath
                xlink:href="#p" startOffset="50%">HHHHHH</textPath></text>
            <text id="shared" text-decoration="line-through"><textPath
                xlink:href="#p" startOffset="50%">HHH<tspan fill="#06c">HHH</tspan></textPath></text>
            </svg>)";
        auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto const layout = [&](char const *id) -> Text::Layout const & {
            return cast<SPText>(doc->getObjectById(id))->layout;
        };
        EXPECT_TRUE(Text::path_decoration_gap(layout("gap"), 0));
        EXPECT_EQ(layout("whole").decoration(0).under.size(), 1u);
        auto const left = layout("shared").decoration(0).over.boundsExact();
        auto const right = layout("shared").decoration(1).over.boundsExact();
        ASSERT_TRUE(left && right);
        EXPECT_NEAR(left->right(), example.middle, 1e-6);
        EXPECT_NEAR(right->left(), example.middle, 1e-6);
    }
}

TEST_F(SPItemTest, IndependentLineGapsRequireTwoVisibleRuns)
{
    // The same two independent strikethroughs, with just the second run or
    // both of them suppressed. A clip silhouette never prints its own ink.
    std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
        width="320" height="100" font-size="24" text-anchor="middle">
        <defs><path id="bend" d="M20 76 L160 25 L300 76"/>
            <filter id="soft"><feGaussianBlur stdDeviation="1"/></filter>
        </defs>)";
    auto const add = [&](std::string id, std::string extra = "") {
        svg += "<text id=\"" + id + R"("><textPath xlink:href="#bend" startOffset="50%"><tspan
            style="text-decoration:line-through #c00">HHH</tspan><tspan )" + extra +
            R"( style="text-decoration:line-through #06c">HHH</tspan></textPath></text>)";
    };
    add("painted");
    add("hidden", R"(visibility="hidden")");
    add("transparent", R"(opacity="0")");
    add("translucent", R"(opacity=".5")");
    add("shifted", R"(baseline-shift="2")");
    add("rotated", R"(rotate=".003")");
    svg += R"svg(<g filter="url(#soft)">)svg";
    add("effect");
    svg += R"(</g><g opacity="0">)";
    add("ancestor");
    svg += "</g><defs><clipPath>";
    add("clip");
    svg += "</clipPath><mask>";
    add("mask");
    svg += "</mask><marker>";
    add("marker");
    svg += "</marker></defs></svg>";
    auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    for (auto id : {"painted", "hidden", "transparent", "translucent", "shifted", "rotated",
                    "effect", "ancestor", "clip", "mask", "marker"}) {
        SCOPED_TRACE(id);
        auto const *text = cast<SPText>(doc->getObjectById(id));
        ASSERT_TRUE(text);
        EXPECT_EQ(Text::path_decoration_gap(text->layout, 0), id == "painted"sv);
    }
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
