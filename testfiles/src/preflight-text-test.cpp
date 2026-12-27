// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>
#include <2geom/affine.h>
#include <2geom/rect.h>
#include <glibmm/i18n.h>
#include "document.h"
#include "inkscape.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "preflight/report.h"
#include "preflight/text.h"
#include "style.h"
#include "text-editing.h"
#include "text-overset.h"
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

TEST_F(PreflightTextTest, HiddenTextRunsDoNotReportFontsOrBorrowTrimSpace)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' y='50'>"
        "<tspan x='1' opacity='0' proof:font-missing='Hidden-Font' font-size='4'>HHH</tspan>"
        "<tspan visibility='hidden'><tspan x='8' font-size='3'>H</tspan>"
        "<tspan id='visible' x='80' visibility='visible'>H</tspan></tspan>"
        "<tspan opacity='0'><tspan x='1' opacity='1'>HHH</tspan></tspan>"
        "<tspan id='after' x='100'>H</tspan></text>"));
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    auto const result = inspect_text(*item, Geom::identity(), 1.);
    ASSERT_EQ(result.runs.size(), 2u);
    EXPECT_EQ(result.runs.front().carrier, doc->getObjectById("visible"));
    EXPECT_EQ(result.runs.back().carrier, doc->getObjectById("after"));
    Policy policy;
    policy.text_margin_mm = 5;
    auto const report = inspect(*doc, policy);
    for (auto rule : {Rule::SmallType, Rule::MissingFont, Rule::TextNearTrim}) {
        EXPECT_EQ(std::ranges::count(report.findings, rule, &Finding::rule), 0);
    }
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

TEST_F(PreflightTextTest, RetainedOversetStaysVisibleWhileEditing)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' proof:text-frame='M0 0 H190 V35 H0 Z' proof:text-overflow='&#10;tail&#10;'>"
        "<tspan x='8' y='26' proof:line-end='break'>A</tspan></text>"));
    auto check = [&](bool hidden) {
        EXPECT_FALSE(item->layout.inputTruncated());
        EXPECT_EQ(Text::has_overset(item), hidden);
        auto *description = item->description();
        EXPECT_EQ(std::string_view(description).find(_(" [truncated]")) != std::string_view::npos, hidden);
        g_free(description);
        auto const report = inspect(*doc);
        EXPECT_EQ(std::ranges::count(report.findings, Rule::Overset, &Finding::rule), hidden ? 1 : 0);
    };
    check(true);
    iterator_pair deletion;
    ASSERT_TRUE(sp_te_delete(item, item->layout.begin(), item->layout.end(), deletion));
    doc->ensureUpToDate();
    ASSERT_EQ(item, doc->getObjectById("text"));
    EXPECT_TRUE(sp_te_output_is_empty(item));
    EXPECT_STREQ(item->getAttribute("proof:text-overflow"), "\ntail\n");
    check(true);
    item->getRepr()->setAttribute("proof:text-overflow", "\n\n");
    check(false);
    item->getRepr()->setAttribute("proof:text-overflow", " \n");
    check(true);
    item->getRepr()->setAttribute("proof:text-overflow", nullptr);
    check(false);
}

TEST_F(PreflightTextTest, RetainedOversetIsFindableEvenWithoutAVisibleLine)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<text id='text' proof:text-frame='M0 0 H190 V22 H0 Z' proof:text-overflow='whole story&#10;'/>"
        "<text id='tail' proof:text-frame='M0 25 H190 V47 H0 Z' proof:text-overflow='one&#10;two&#10;'>"
        "<tspan x='8' y='43' proof:line-end='break'>A</tspan></text>"
        "<text id='space' proof:text-frame='M0 50 H190 V72 H0 Z' proof:text-overflow=' &#10;'>"
        "<tspan x='8' y='68' proof:line-end='wrap'>B</tspan></text>"
        "<text id='returns' proof:text-frame='M0 75 H190 V97 H0 Z' proof:text-overflow='&#10;&#10;'>"
        "<tspan x='8' y='93' proof:line-end='break'>C</tspan></text>"
        "<text id='hidden' display='none' proof:text-frame='M0 0 H190 V22 H0 Z' proof:text-overflow='hidden'/>"));
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const report = inspect(*doc);
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_EQ(report.count(Severity::Problem), 3u);
    for (auto const *id : {"text", "tail", "space"}) {
        SCOPED_TRACE(id);
        EXPECT_EQ(std::ranges::count_if(report.findings, [&](Finding const &f) {
            return f.rule == Rule::Overset && f.severity == Severity::Problem && f.object == id &&
                   f.source == id && f.page == (f.object == "text" ? 0u : 1u);
        }), 1);
    }
}

TEST_F(PreflightTextTest, OversetNamesEachCloneAndRechecksItsSource)
{
    ASSERT_NO_FATAL_FAILURE(open(R"svg(
      <defs><text id="text" proof:text-frame="M0 0 H155 V58 H0 Z" proof:text-overflow="tail">
        <tspan x="8" y="25">First</tspan></text></defs>
      <g xmlns:xlink="http://www.w3.org/1999/xlink">
        <use id="left" xlink:href="#text" x="15"/>
        <use id="right" xlink:href="#text" x="200"/>
      </g>)svg"));
    auto const report = inspect(*doc);
    for (auto const *id : {"left", "right"}) {
        SCOPED_TRACE(id);
        EXPECT_EQ(std::ranges::count_if(report.findings, [&](Finding const &f) {
            return f.rule == Rule::Overset && f.object == id && f.source == "text" && f.page == 1u;
        }), 1);
    }
    item->getRepr()->setAttribute("proof:text-overflow", nullptr);
    doc->ensureUpToDate();
    EXPECT_EQ(std::ranges::count(inspect(*doc).findings, Rule::Overset, &Finding::rule), 0);
}

TEST_F(PreflightTextTest, UnusableFrameMetadataIsUnchecked)
{
    for (auto const *attrs : {"proof:text-overflow='orphan'", "proof:text-frame='M0 0 V20 Z'",
                              "proof:text-frame='M0 0 H40 V20 H0 Z bad' proof:text-overflow='tail'"}) {
        SCOPED_TRACE(attrs);
        ASSERT_NO_FATAL_FAILURE(open(std::string("<text id='text' x='8' y='30' ") + attrs + ">A</text>"));
        auto const report = inspect(*doc);
        EXPECT_EQ(report.count(Severity::Problem), 0u);
        EXPECT_EQ(std::ranges::count_if(report.findings, [](Finding const &f) {
            return f.rule == Rule::TextLayout && f.severity == Severity::NotChecked && f.object == "text";
        }), 1);
    }
}

TEST_F(PreflightTextTest, LiveTruncationAndRetainedOversetCountOnce)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<defs><rect id='small' x='5' y='5' width='12' height='15'/></defs>"
        "<text id='text' style='shape-inside:url(#small)' proof:text-frame='M5 5 H17 V20 H5 Z' "
        "proof:text-overflow='tail'>Some words that cannot fit</text>"));
    ASSERT_TRUE(item->layout.inputTruncated());
    auto const report = inspect(*doc);
    EXPECT_EQ(std::ranges::count(report.findings, Rule::Overset, &Finding::rule), 1);
}

TEST_F(PreflightTextTest, RetainedFrameBoundsFollowTheTransformedOutline)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<g transform='translate(100 20)'><text id='text' transform='matrix(2 1 -1 2 3 4)' "
        "proof:text-frame='M1 2 H11 L1 7 Z' proof:text-overflow='hidden&#10;'/></g>"));
    ASSERT_FALSE(item->desktopVisualBounds());
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    auto check = [&](Geom::Rect const &document_box) {
        auto const box = retained_frame_bounds(*item);
        ASSERT_TRUE(box);
        auto const expected = document_box * doc->doc2dt();
        EXPECT_NEAR(box->left(), expected.left(), 1e-8);
        EXPECT_NEAR(box->right(), expected.right(), 1e-8);
        EXPECT_NEAR(box->top(), expected.top(), 1e-8);
        EXPECT_NEAR(box->bottom(), expected.bottom(), 1e-8);
    };
    // The transformed triangle reaches y=39. Its local bounding rectangle
    // would include an extra corner at y=49.
    check(Geom::Rect(98, 29, 123, 39));
    EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
    item->setAttribute("transform", "matrix(0 2 3 0 5 7)");
    doc->ensureUpToDate();
    check(Geom::Rect(111, 29, 126, 49));
    item->transform = Geom::Affine(1, 1, 2, 2, 3, 4); // Singular, with nonzero width and height.
    EXPECT_FALSE(retained_frame_bounds(*item));
    item->transform = Geom::Affine(1, 0, 0, 1, std::numeric_limits<double>::infinity(), 4);
    EXPECT_FALSE(retained_frame_bounds(*item));
}

TEST_F(PreflightTextTest, RetainedFrameBoundsRejectUnusableOrIndirectTargets)
{
    ASSERT_NO_FATAL_FAILURE(open(
        "<defs><text id='text' proof:text-frame='M0 0 H80 V30 H0 Z'/></defs>"
        "<g xmlns:xlink='http://www.w3.org/1999/xlink'><use id='copy' xlink:href='#text' x='20'/></g>"
        "<text id='flow' x='0' y='24' style='inline-size:70px' proof:text-frame='M0 0 H80 V30 H0 Z'>A</text>"));
    auto const *copy = cast<SPUse>(doc->getObjectById("copy"));
    ASSERT_TRUE(copy && copy->child);
    EXPECT_FALSE(retained_frame_bounds(*copy));
    EXPECT_FALSE(retained_frame_bounds(*copy->child));
    EXPECT_FALSE(retained_frame_bounds(*item));
    auto const *flow = cast<SPText>(doc->getObjectById("flow"));
    ASSERT_TRUE(flow && flow->has_inline_size());
    EXPECT_FALSE(retained_frame_bounds(*flow));

    ASSERT_NO_FATAL_FAILURE(open("<text id='text'/>"));
    EXPECT_FALSE(retained_frame_bounds(*item));
    for (auto path : {"M0 0 H80 V30 H0 Z invalid", "M0 0 H80", "M2 3 L8 9 L12 13 Z", "M0 0 H80 V0.01 H0 Z"}) {
        SCOPED_TRACE(path);
        item->setAttribute("proof:text-frame", path);
        EXPECT_FALSE(retained_frame_bounds(*item));
    }
}

std::vector<Finding> trim_findings(Report const &report)
{
    std::vector<Finding> rows;
    for (auto const &row : report.findings) {
        if (row.rule == Rule::TextNearTrim) rows.push_back(row);
    }
    return rows;
}

TEST_F(PreflightTextTest, TextMarginFollowsLiveLayoutAndReportsOncePerPlacement)
{
    ASSERT_NO_FATAL_FAILURE(open("<text id='text' x='7' y='48'>H<tspan fill='blue'>H</tspan></text>"));
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const bounds = item->visualBounds(item->i2doc_affine());
    ASSERT_TRUE(bounds);
    double const gap = bounds->left() * 25.4 / 96;
    ASSERT_GT(gap, 0);
    EXPECT_TRUE(trim_findings(inspect(*doc)).empty());
    Policy policy;
    policy.text_margin_mm = gap;
    EXPECT_TRUE(trim_findings(inspect(*doc, policy)).empty());
    policy.text_margin_mm += .01;
    auto const rows = trim_findings(inspect(*doc, policy));
    ASSERT_EQ(rows.size(), 1u);
    auto const &row = rows.front();
    EXPECT_EQ(row.severity, Severity::Warning);
    EXPECT_EQ(row.object, "text");
    EXPECT_EQ(row.source, "text");
    EXPECT_EQ(row.page, 1u);
    EXPECT_EQ(row.edge, TrimEdge::Left);
    ASSERT_TRUE(row.value);
    EXPECT_DOUBLE_EQ(row.value->low, gap);
    EXPECT_EQ(row.value->high, row.value->low);
    EXPECT_EQ(row.value->limit, policy.text_margin_mm);
    policy.output_scale = 2;
    EXPECT_TRUE(trim_findings(inspect(*doc, policy)).empty());
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    policy.output_scale = 1;
    item->setAttribute("transform", "translate(100 0)");
    EXPECT_TRUE(trim_findings(inspect(*doc, policy)).empty());
}

TEST_F(PreflightTextTest, TextMarginFollowsReflectedCloneAndNamesItsSource)
{
    ASSERT_NO_FATAL_FAILURE(open(R"svg(
      <defs><text id="text" y="45">H</text></defs>
      <g xmlns:xlink="http://www.w3.org/1999/xlink">
        <use id="middle" xlink:href="#text" x="150"/>
        <use id="right" xlink:href="#text" transform="translate(396 0) scale(-1 1)"/>
      </g>)svg"));
    Policy policy;
    policy.text_margin_mm = 3;
    auto const rows = trim_findings(inspect(*doc, policy));
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].object, "right");
    EXPECT_EQ(rows[0].source, "text");
    EXPECT_EQ(rows[0].edge, TrimEdge::Right);
}

TEST_F(PreflightTextTest, TextMarginUsesClipsAndSkipsEffectsAndUnpaintedType)
{
    ASSERT_NO_FATAL_FAILURE(open(R"svg(
      <defs>
        <clipPath id="clip"><rect x="30" width="200" height="100"/></clipPath>
        <mask id="fade"><rect width="100" height="100" fill="white"/></mask>
        <filter id="blur"><feGaussianBlur stdDeviation="1"/></filter>
      </defs>
      <g clip-path="url(#clip)"><text id="text" x="1" y="25">HHHHHH</text></g>
      <text id="hidden" x="1" y="45" visibility="hidden">H</text>
      <text id="none" x="1" y="45" fill="none">H</text>
      <text id="empty" x="1" y="45" xml:space="preserve">   </text>
      <g mask="url(#fade)"><text id="masked" x="1" y="45">H</text></g>
      <text id="blurred" filter="url(#blur)" x="1" y="65">H</text>
      <text id="stroke" x="1" y="85" fill="none" stroke="red">H</text>
      <path d="M1,40h8v8z" fill="blue"/>)svg"));
    Policy policy;
    policy.text_margin_mm = 3;
    auto const rows = trim_findings(inspect(*doc, policy));
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().object, "stroke");
    EXPECT_EQ(rows.front().edge, TrimEdge::Left);
}

TEST_F(PreflightTextTest, TextMarginChecksEachShiftedTrimEvenWithBleed)
{
    if (!Application::exists()) Application::create(false);
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
           width="400" height="200" viewBox="-24 64 200 100">
        <defs>
          <view id="first" viewBox="-24 64 100 100" inkscape:bleed="40"/>
          <view id="second" viewBox="76 64 100 100" inkscape:bleed="40"/>
        </defs>
        <g font-family="sans-serif" font-size="16">
          <text id="cross" x="70" y="114">HHH</text>
          <text id="bleed-only" x="-54" y="114">H</text>
        </g>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    Policy policy;
    policy.text_margin_mm = 3;
    for (bool bleed : {true, false}) {
        policy.include_page_bleed = bleed;
        auto const report = inspect(*doc, policy);
        ASSERT_EQ(report.pages.size(), 2u);
        EXPECT_EQ(report.pages[0].bleed_included, bleed);
        auto const rows = trim_findings(report);
        ASSERT_EQ(rows.size(), 2u) << json(report);
        for (unsigned i = 0; i < 2; ++i) {
            EXPECT_EQ(rows[i].object, "cross");
            EXPECT_EQ(rows[i].page, i + 1);
            EXPECT_EQ(rows[i].edge, i ? TrimEdge::Left : TrimEdge::Right);
            ASSERT_TRUE(rows[i].value);
            EXPECT_LT(rows[i].value->low, 0);
        }
    }
}

} // namespace
} // namespace Inkscape::Preflight
