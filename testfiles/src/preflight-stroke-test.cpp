// SPDX-License-Identifier: GPL-2.0-or-later
#include <cmath>
#include <limits>
#include <stdexcept>
#include <2geom/affine.h>
#include <gtest/gtest.h>

#include "doc-per-case-test.h"
#include "document.h"
#include "object/sp-shape.h"
#include "object/sp-use.h"
#include "preflight/stroke.h"

namespace {
using namespace Inkscape;
using namespace Inkscape::Preflight;

struct PreflightStrokeTest : DocPerCaseTest {
    std::unique_ptr<SPDocument> doc;
    Geom::Affine const stretch{4, 0, 0, 1, 0, 0};

    void load(std::string const &body)
    {
        doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='100' height='100'>"
            "<g stroke='black' stroke-width='2' fill='none'>" + body + "</g></svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
    }

    SPShape const &shape(char const *id) const
    {
        auto node = doc->getObjectById(id);
        if (auto use = cast<SPUse>(node)) node = use->child;
        auto path = cast<SPShape>(node);
        if (!path) throw std::runtime_error("Missing shape " + std::string(id));
        return *path;
    }

    static void tight(StrokeInspection pen, double width)
    {
        ASSERT_EQ(pen.kind, StrokeKind::Bounded);
        EXPECT_FALSE(pen.dashed);
        EXPECT_LE(pen.low_pt, width);
        EXPECT_GE(pen.high_pt, width);
        EXPECT_LT(pen.high_pt - pen.low_pt, 1e-10);
    }
};

TEST_F(PreflightStrokeTest, DirectionScaleShearAndClosingEdge)
{
    load("<path id='h' d='M0 0 H10'/><path id='v' d='M0 0 V10'/>"
         "<path id='closed' d='M0 0 V10 L10 0 Z'/>");
    tight(inspect_stroke(shape("h"), stretch, 1), 1.5);
    tight(inspect_stroke(shape("v"), stretch, 1), 6);
    tight(inspect_stroke(shape("v"), stretch, .5), 3);
    tight(inspect_stroke(shape("closed"), stretch, 1), 1.5);
    tight(inspect_stroke(shape("h"), Geom::Affine(1, 2, 0, 1, 8, 4), 1), 1.5 / std::sqrt(5.));
    tight(inspect_stroke(shape("h"), Geom::Affine(-4, 0, 0, 1, 8, 4), 1), 1.5);
}

TEST_F(PreflightStrokeTest, PrincipalTangentInEitherDirectionAndCusp)
{
    load("<path id='positive' d='M0 0 C1 -1 2 -1 3 0'/><path id='negative' d='M0 0 C-1 -1 -2 -1 -3 0'/>"
         "<path id='cusp' d='M0 0 Q2 1 0 0'/>");
    // Only the midpoint reaches the horizontal principal direction.
    tight(inspect_stroke(shape("positive"), stretch, 1), 1.5);
    tight(inspect_stroke(shape("negative"), stretch, 1), 1.5);
    auto cusp = inspect_stroke(shape("cusp"), stretch, 1);
    ASSERT_EQ(cusp.kind, StrokeKind::Bounded);
    double const regular = 6 / std::sqrt(13.);
    EXPECT_LE(cusp.low_pt, regular);
    EXPECT_GE(cusp.high_pt, regular);
    EXPECT_LT(cusp.high_pt, 2);
}

TEST_F(PreflightStrokeTest, DashesDoNotSupplyWitnesses)
{
    load("<path id='truncated' d='M0 0 h.01' stroke-dasharray='10 10'/>"
         "<path id='gap' d='M0 0 h.01' stroke-dasharray='10 10' stroke-dashoffset='15'/>");
    for (auto id : {"gap", "truncated"}) {
        auto const pen = inspect_stroke(shape(id), stretch, 1);
        ASSERT_EQ(pen.kind, StrokeKind::Bounded);
        EXPECT_TRUE(pen.dashed);
        EXPECT_LE(pen.low_pt, 1.5);
        EXPECT_GE(pen.high_pt, 6);
    }
}

TEST_F(PreflightStrokeTest, DeviceHairlineVersusAbsentAndDegenerate)
{
    load("<path id='zero' d='M0 0 H10' stroke-width='0'/>"
         "<path id='hair' d='M0 0 H10' style='-inkscape-stroke:hairline;stroke-width:0'/>"
         "<path id='fixed' d='M0 0 H10' vector-effect='non-scaling-stroke'/>"
         "<path id='point' d='M4 4 L4 4'/><path id='regular' d='M0 0 H10'/>");
    EXPECT_EQ(inspect_stroke(shape("zero"), stretch, 1).kind, StrokeKind::Absent);
    EXPECT_EQ(inspect_stroke(shape("hair"), stretch, 1).kind, StrokeKind::Hairline);
    EXPECT_EQ(inspect_stroke(shape("fixed"), stretch, 1).kind, StrokeKind::Unknown);
    EXPECT_EQ(inspect_stroke(shape("point"), stretch, 1).kind, StrokeKind::Unknown);
    auto const &path = shape("regular");
    EXPECT_EQ(inspect_stroke(path, Geom::Affine(1, 2, 2, 4, 0, 0), 1).kind, StrokeKind::Unknown);
    EXPECT_EQ(inspect_stroke(path, stretch, std::numeric_limits<double>::infinity()).kind, StrokeKind::Unknown);
    EXPECT_EQ(inspect_stroke(path, stretch, 0).kind, StrokeKind::Unknown);
}

TEST_F(PreflightStrokeTest, EachCloneHasItsOwnPen)
{
    load("<defs><path id='source' d='M0 0 V10' stroke='black' stroke-width='2'/></defs>"
         "<use id='ordinary' xlink:href='#source' transform='scale(4 1)'/>"
         "<use id='even' xlink:href='#source' transform='scale(4 1)' proof:even-stroke='true'/>"
         "<use id='quarter' xlink:href='#source' transform='scale(4 1)' proof:even-stroke='true' proof:stroke-scale='.25'/>"
         "<use id='fallback' xlink:href='#source' transform='scale(4 1)' "
         "style='stroke-width:1;vector-effect:non-scaling-stroke;-inkscape-stroke:hairline'/>");
    auto width = [&](char const *id) {
        auto const &item = shape(id);
        return inspect_stroke(item, item.i2doc_affine(), 1);
    };
    tight(width("ordinary"), 6);
    tight(width("even"), 3);
    tight(width("quarter"), .75);
    tight(width("fallback"), 3);
    tight(width("source"), 1.5);
}

} // namespace
