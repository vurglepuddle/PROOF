// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include <2geom/affine.h>
#include "document.h"
#include "inkscape.h"
#include "object/sp-text.h"
#include "preflight/text.h"
#include "style.h"
#include "xml/repr.h"

namespace Inkscape::Preflight {
namespace {

class PreflightTextTest : public ::testing::Test
{
protected:
    void open(std::string const &body)
    {
        if (!Application::exists()) Application::create(false);
        doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' width='400' height='100'>"
            "<g font-size='16' font-family='sans-serif'>" + body + "</g></svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        item = cast<SPText>(doc->getObjectById("text"));
        ASSERT_TRUE(item);
    }
    std::unique_ptr<SPDocument> doc;
    SPText *item = nullptr;
};

bool has(std::vector<TextIssue> const &issues, TextIssue issue)
{
    return std::ranges::find(issues, issue) != issues.end();
}

TEST_F(PreflightTextTest, MeasuresRenderedSpansAtFinalSizeWithoutChangingTheSource)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' x='8' y='30'>A<tspan id='small' font-size='50%' fill='#e23'>B</tspan></text>"));
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    auto result = inspect_text(*item, Geom::Affine(0, -2, -.5, 0, 77, 123), .5);
    ASSERT_TRUE(result.issues.empty());
    ASSERT_EQ(result.runs.size(), 2u);
    auto const &base = result.runs[0];
    auto const &small = result.runs[1];
    EXPECT_EQ(base.carrier, item);
    EXPECT_EQ(small.carrier, doc->getObjectById("small"));
    ASSERT_TRUE(base.style && small.style);
    EXPECT_TRUE(small.style->fill.isColor());
    EXPECT_NE(small.style->fill.getColor(), base.style->fill.getColor());
    EXPECT_NE(small.span_index, base.span_index);
    EXPECT_NE(small.input_index, base.input_index);
    ASSERT_TRUE(base.em && small.em);
    EXPECT_NEAR(base.em->min_pt, 3., 1e-5);
    EXPECT_NEAR(base.em->max_pt, 12., 1e-5);
    EXPECT_NEAR(small.em->min_pt, 1.5, 1e-5);
    EXPECT_NEAR(small.em->max_pt, 6., 1e-5);
    EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
}

TEST_F(PreflightTextTest, MeasuresShapedEmIncludingLengthAdjustment)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' x='8' y='30' textLength='200' lengthAdjust='spacingAndGlyphs'>HH</text>"));
    auto result = inspect_text(*item, Geom::identity(), 1.);
    ASSERT_FALSE(result.runs.empty());
    auto const &run = result.runs.front();
    ASSERT_TRUE(run.em);
    EXPECT_NEAR(run.em->min_pt, 12., 1e-4);
    EXPECT_GT(run.em->max_pt, 24.);
}

TEST_F(PreflightTextTest, DistinguishesMissingFontFromFallbackAndAnOverriddenFamily)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' x='8' y='30' proof:font-missing='Original-Bold'>"
        "<tspan id='standin' fill='#b22'>A</tspan><tspan id='generic' font-family='serif'>B</tspan>"
        "<tspan id='fallback' font-family='ProofMissingFamily70921'>C</tspan></text>"));
    auto result = inspect_text(*item, Geom::identity(), 1.);
    ASSERT_EQ(result.runs.size(), 3u);
    EXPECT_EQ(result.runs[0].requested_family, "Original-Bold");
    EXPECT_TRUE(has(result.runs[0].issues, TextIssue::MissingFont));
    EXPECT_FALSE(result.runs[0].actual_family.empty());
    EXPECT_TRUE(result.runs[1].issues.empty());
    EXPECT_TRUE(has(result.runs[2].issues, TextIssue::FontSubstituted));
    EXPECT_FALSE(has(result.runs[2].issues, TextIssue::MissingFont));
}

TEST_F(PreflightTextTest, MeasuresShearAndRejectsInvalidFinalMaps)
{
    ASSERT_NO_FATAL_FAILURE(open("<text id='text' x='8' y='30'>A</text>"));
    auto result = inspect_text(*item, Geom::Affine(1, 0, 1, 1, 0, 0), 1.);
    ASSERT_EQ(result.runs.size(), 1u);
    ASSERT_TRUE(result.runs.front().em);
    EXPECT_NEAR(result.runs.front().em->min_pt, 6. * (std::sqrt(5.) - 1.), 1e-6);
    EXPECT_NEAR(result.runs.front().em->max_pt, 6. * (std::sqrt(5.) + 1.), 1e-6);
    for (double scale : {0., -1., std::numeric_limits<double>::infinity()}) {
        auto invalid = inspect_text(*item, Geom::identity(), scale);
        EXPECT_TRUE(has(invalid.issues, TextIssue::InvalidPlacement));
        ASSERT_EQ(invalid.runs.size(), 1u);
        EXPECT_FALSE(invalid.runs.front().em);
    }
    auto collapsed = inspect_text(*item, Geom::Scale(1, 0), 1.);
    EXPECT_TRUE(has(collapsed.issues, TextIssue::InvalidPlacement));
}

TEST_F(PreflightTextTest, IgnoresWhitespaceAndAReplacedStandIn)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' xml:space='preserve' proof:font-missing='Old-Bold'"
        " style='-inkscape-font-specification:sans-serif' x='8' y='30'>"
        "A<tspan font-size='1' proof:font-missing='SpacesOnly'>   </tspan></text>"));
    auto result = inspect_text(*item, Geom::identity(), 1.);
    ASSERT_EQ(result.runs.size(), 1u);
    EXPECT_TRUE(result.runs.front().issues.empty());
    ASSERT_TRUE(result.runs.front().em);
    EXPECT_NEAR(result.runs.front().em->min_pt, 12., 1e-5);
}

} // namespace
} // namespace Inkscape::Preflight
