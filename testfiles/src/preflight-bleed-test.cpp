// SPDX-License-Identifier: GPL-2.0-or-later
#include <limits>
#include <stdexcept>
#include <2geom/affine.h>
#include <2geom/rect.h>
#include <gtest/gtest.h>

#include "doc-per-case-test.h"
#include "document.h"
#include "object/sp-use.h"
#include "preflight/bleed.h"
#include "preflight/paint.h"
#include "preflight/report.h"

namespace {
using namespace Inkscape;
using namespace Inkscape::Preflight;

struct PreflightBleedTest : DocPerCaseTest {
    Geom::Rect const trim{0, 0, 100, 100};
    std::string const square = "<rect id='target' width='10' height='10' fill='device-cmyk(0 0 0 .8)'/>";

    std::string crossing(std::string const &attrs = "fill='#218899'") const
    {
        return "<rect id='target' x='-5' y='20' width='10' height='30' " + attrs + "/>";
    }

    std::optional<Geom::Point> witness(std::string const &body, std::optional<Geom::Affine> placement = {},
                                       std::optional<TrimEdge> edge = {}) const
    {
        auto doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' "
            "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='100' height='100'>" + body + "</svg>");
        if (!doc) throw std::runtime_error("Missing document");
        doc->ensureUpToDate();
        auto *item = cast<SPItem>(doc->getObjectById("target"));
        if (auto use = cast<SPUse>(item)) item = use->child;
        if (!item || !item->style) throw std::runtime_error("Missing target");
        PaintInspector inspector(*doc);
        return bleed_witness(*item, placement.value_or(item->i2doc_affine()), trim,
                             inspector.inspect(*item, *item->style, false), edge);
    }
};

TEST_F(PreflightBleedTest, TextMarginUsesFinalSizeAndAllowsEquality)
{
    Geom::Rect const bounds(10, 10, 90, 90);
    double const distance = 10 * 25.4 / 96;
    EXPECT_FALSE(text_near_trim(bounds, trim, 1, distance));
    EXPECT_FALSE(text_near_trim(bounds, trim, 2, 3));
    auto const gap = text_near_trim(bounds, trim, 1, 3);
    ASSERT_TRUE(gap);
    EXPECT_EQ(gap->edge, TrimEdge::Top); // Four equal gaps.
    EXPECT_DOUBLE_EQ(gap->gap_mm, distance);

    // Even a page smaller than twice the threshold has a nearest side.
    auto const small = text_near_trim(Geom::Rect(21, -9, 25, -6), Geom::Rect(20, -12, 27, -4), .5, 3);
    ASSERT_TRUE(small);
    EXPECT_EQ(small->edge, TrimEdge::Left);
    EXPECT_DOUBLE_EQ(small->gap_mm, .5 * 25.4 / 96);
}

TEST_F(PreflightBleedTest, TextMarginMeasuresCrossingsAndSkipsBleedOnlyBounds)
{
    auto const right = text_near_trim(Geom::Rect(85, 40, 105, 103), trim, 2, 3);
    ASSERT_TRUE(right);
    EXPECT_EQ(right->edge, TrimEdge::Right);
    EXPECT_DOUBLE_EQ(right->gap_mm, -10 * 25.4 / 96);
    auto const bottom = text_near_trim(Geom::Rect(50, 90, 70, 100), trim, 1, .01);
    ASSERT_TRUE(bottom);
    EXPECT_EQ(bottom->edge, TrimEdge::Bottom);
    EXPECT_EQ(bottom->gap_mm, 0);

    EXPECT_FALSE(text_near_trim(Geom::Rect(-4, 20, 0, 30), trim, 1, 3));
    EXPECT_FALSE(text_near_trim(Geom::Rect(10, 101, 20, 105), trim, 1, 3));
    EXPECT_FALSE(text_near_trim(Geom::Rect(2, 10, 2, 20), trim, 1, 3));
    EXPECT_FALSE(text_near_trim(trim, trim, 1, 0));
    EXPECT_FALSE(text_near_trim(trim, trim, 0, 3));
    EXPECT_FALSE(text_near_trim(trim, trim, std::numeric_limits<double>::infinity(), 3));
}

TEST_F(PreflightBleedTest, OpenEdgesAfterRotationReflectionAndShear)
{
    auto left = witness(crossing());
    ASSERT_TRUE(left);
    EXPECT_EQ(left->x(), 0);
    EXPECT_GT(left->y(), 20);
    EXPECT_LT(left->y(), 50);
    auto right = witness("<g transform='matrix(-2 0 .5 1 110 10)'>" + square + "</g>");
    ASSERT_TRUE(right);
    EXPECT_EQ(right->x(), 100);
    EXPECT_GT(right->y(), 10);
    EXPECT_LT(right->y(), 20);
    auto top = witness(square, Geom::Affine(1, 1, -1, 1, 50, -4));
    ASSERT_TRUE(top);
    EXPECT_EQ(top->y(), 0);
    EXPECT_GT(top->x(), 46);
    EXPECT_LT(top->x(), 54);
    auto bottom = witness(square, Geom::Affine(-1, 1, -1, -1, 60, 96));
    ASSERT_TRUE(bottom);
    EXPECT_EQ(bottom->y(), 100);
    EXPECT_GT(bottom->x(), 44);
    EXPECT_LT(bottom->x(), 56);
}

TEST_F(PreflightBleedTest, BoundingBoxesAndGrazingAreInsufficient)
{
    // The rotated square's bounds enter the page in both cases. Its fill
    // first misses the corner, then touches the corner at exactly one point.
    EXPECT_FALSE(witness(square, Geom::Affine(1, 1, -1, 1, -6, -16)));
    EXPECT_FALSE(witness(square, Geom::Affine(1, 1, -1, 1, -5, -15)));
    EXPECT_FALSE(witness(square, Geom::Affine(1, 0, 0, 1, -10, 40)));
    EXPECT_FALSE(witness(square, Geom::Affine(1, 0, 0, 1, 0, 40)));
    EXPECT_FALSE(witness(square, Geom::Affine(1, 1, 2, 2, -5, 40)));
    EXPECT_FALSE(witness(square, Geom::Affine(1, 0, 0, 1, -5, std::numeric_limits<double>::infinity())));
    EXPECT_FALSE(witness("<rect id='target' x='-5' y='20' width='10' height='0'/>"));
}

TEST_F(PreflightBleedTest, PaperSpecialInksAndPaintServers)
{
    for (auto attrs : {"fill='#ffffff'", "fill='device-cmyk(0 0 0 0)'", "fill='lab(50 20 14)'",
                       "fill='none'", "fill='rgba(0, 0, 0, .8)'", "fill='url(#missing) #ff0000'",
                       "proof:ink='All' fill='#222222'"}) {
        SCOPED_TRACE(attrs);
        EXPECT_FALSE(witness(crossing(attrs)));
    }
    for (auto ink : {"All", "White"}) {
        SCOPED_TRACE(ink);
        auto const alt = std::string(ink) == "All" ? "device-cmyk(1 1 1 1)" : "device-cmyk(0 0 0 0)";
        EXPECT_FALSE(witness(std::string("<defs><linearGradient id='s' inkscape:swatch='solid' proof:ink='") +
                             ink + "' proof:ink-alternate='" + alt + "'><stop stop-color='#000000'/>"
                             "</linearGradient></defs>" + crossing("fill='url(#s)'")));
    }
    EXPECT_FALSE(witness("<defs><linearGradient id='g'><stop stop-color='red'/>"
                         "<stop offset='.5' stop-color='white'/><stop offset='1' stop-color='blue'/>"
                         "</linearGradient></defs>" + crossing("fill='url(#g)'")));
}

TEST_F(PreflightBleedTest, DoesNotSeeThroughLaterArtwork)
{
    std::string const cover = "<rect x='-10' width='30' height='100' fill='white'/>";
    EXPECT_TRUE(witness(cover + "<g>" + crossing() + "</g>"));
    EXPECT_FALSE(witness(crossing() + cover));
    EXPECT_FALSE(witness("<g>" + crossing() + "</g>" + cover));
    EXPECT_FALSE(witness("<defs><rect id='base' x='-5' y='20' width='10' height='30'/></defs>"
                         "<use id='target' xlink:href='#base'/>"));
}

TEST_F(PreflightBleedTest, DisjointRectanglesAtEveryAncestor)
{
    // The first white patch overlaps the source higher up the same trim
    // edge. The next would cover the witness without its parent transform.
    auto const body = "<g transform='translate(-20 0)'><g transform='translate(20 0)'>" + crossing() +
        "<rect x='-4' y='21' width='8' height='6' fill='white'/></g>"
        "<rect x='-5' y='31' width='10' height='8' fill='white'/></g>"
        "<rect transform='matrix(-1 .5 .25 1 70 30)' width='10' height='10' fill='white'/>";
    auto const point = witness(body);
    ASSERT_TRUE(point);
    EXPECT_EQ(point->x(), 0);
    EXPECT_DOUBLE_EQ(point->y(), 35);

    // A later sibling of the group lands on the witness in document space.
    EXPECT_FALSE(witness("<g transform='translate(-20 0)'><g transform='translate(20 0)'>" + crossing() +
                         "</g><rect x='17' y='30' width='6' height='10' fill='white'/></g>"));
    EXPECT_FALSE(witness(body + "<rect transform='matrix(-1 1 1 1 0 25)' width='10' height='10' fill='white'/>"));
}

TEST_F(PreflightBleedTest, OnlyTheExposedWitnessQualifies)
{
    std::string const corner = "<rect id='target' x='-5' y='-5' width='15' height='15' fill='black'/>"
                               "<rect x='4' y='-1' width='2' height='2' fill='white'/>";
    EXPECT_FALSE(witness(corner, {}, TrimEdge::Top));
    EXPECT_TRUE(witness(corner, {}, TrimEdge::Left));
    auto const point = witness(corner);
    ASSERT_TRUE(point);
    EXPECT_EQ(point->x(), 0);
    EXPECT_GT(point->y(), 0);
}

TEST_F(PreflightBleedTest, TouchingOrUncertainLaterArtwork)
{
    EXPECT_FALSE(witness(crossing() + "<rect x='0' y='30' width='10' height='10'/>"));
    // Nearest rounding can put 3 * .1 - .3 just above zero.
    EXPECT_FALSE(witness(crossing() +
        "<rect x='3' width='10' height='10' transform='matrix(.1 0 0 1 -.3 30)'/>"));
    std::string const defs = "<defs><filter id='blur'><feGaussianBlur stdDeviation='3'/></filter>"
                             "<clipPath id='clip'><rect width='30' height='50'/></clipPath>"
                             "<mask id='mask'><rect width='30' height='50' fill='white'/></mask>"
                             "<marker id='m'><rect width='3' height='3'/></marker></defs>";
    for (auto attrs : {"stroke='white' stroke-width='8'", "filter='url(#blur)'", "marker-start='url(#m)'",
                       "mask='url(#mask)'", "clip-path='url(#clip)'", "rx='2'", "opacity='.5'",
                       "transform='matrix(0 0 0 1 10 0)'", "style='mix-blend-mode:multiply'"}) {
        SCOPED_TRACE(attrs);
        EXPECT_FALSE(witness(defs + crossing() +
                             "<rect x='2' y='30' width='10' height='10' " + attrs + "/>"));
    }
    EXPECT_FALSE(witness(crossing() + "<g><rect x='80' width='5' height='5'/></g>"));
    EXPECT_FALSE(witness(crossing() + "<circle cx='80' cy='20' r='5'/>"));
}

TEST_F(PreflightBleedTest, LaterSiblingBudgetSpansGroups)
{
    std::string row;
    for (int i = 0; i < 40; ++i) row += "<rect x='50' width='5' height='5'/>";
    auto const group = "<g>" + crossing() + row + "</g>";
    EXPECT_TRUE(witness(group));
    EXPECT_FALSE(witness(group + row));
}

TEST_F(PreflightBleedTest, ComplexGeometryAndCompositingRemainQuestions)
{
    for (auto attrs : {"rx='1'", "ry='2'", "stroke='black'", "fill-opacity='.9'",
                       "proof:overprint='fill'", "visibility='hidden'", "style='mix-blend-mode:multiply'",
                       "clip-path='url(#missing)'"}) {
        SCOPED_TRACE(attrs);
        EXPECT_FALSE(witness(crossing(attrs)));
    }
    std::string const defs = "<defs><clipPath id='clip'><rect width='10' height='10'/></clipPath>"
                             "<mask id='mask'><rect width='100' height='100' fill='white'/></mask>"
                             "<filter id='blur'><feGaussianBlur stdDeviation='2'/></filter></defs>";
    for (auto attrs : {"opacity='.5'", "style='isolation:isolate'", "clip-path='url(#clip)'",
                       "mask='url(#mask)'", "filter='url(#blur)'"}) {
        SCOPED_TRACE(attrs);
        EXPECT_FALSE(witness(defs + "<g " + attrs + ">" + crossing() + "</g>"));
    }
    EXPECT_FALSE(witness("<svg width='20' height='100'>" + crossing() + "</svg>"));
}

} // namespace
