// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "doc-per-case-test.h"
#include "document.h"
#include "object/sp-object.h"
#include "preflight/report.h"
#include "xml/repr.h"

namespace {
using namespace Inkscape;
using namespace Inkscape::Preflight;

struct PreflightReportTest : DocPerCaseTest {
    std::unique_ptr<SPDocument> doc;

    void load(std::string const &body)
    {
        doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' "
            "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' "
            "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='192' height='96' viewBox='0 0 192 96'>" +
            body + "</svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
    }

    static std::size_t count(Report const &report, Rule rule, std::string const &object = {})
    {
        return std::count_if(report.findings.begin(), report.findings.end(), [&](Finding const &row) {
            return row.rule == rule && (object.empty() || object == row.object);
        });
    }
};

TEST_F(PreflightReportTest, RechecksLeaveDrawingAndPagesAlone)
{
    load(R"svg(<defs>
        <linearGradient id="g"><stop stop-color="red"/><stop offset="1" stop-color="#336699"/></linearGradient>
        <linearGradient id="g2" xlink:href="#g"/>
        <rect id="original" width="8" height="9" fill="url(#g2)"/>
      </defs>
      <use id="copy" x="40" xlink:href="#original"/>
      <rect id="process" x="64" y="10" width="10" height="10" fill="device-cmyk(0 0 0 1)"/>
      <rect id="hidden" width="20" height="20" opacity="0"/>
      <g display="none"><rect width="20" height="20"/></g>
      <rect id="outside" x="210" width="20" height="20"/>)svg");
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto report = inspect(*doc);
    ASSERT_EQ(report.pages.size(), 1u);
    EXPECT_NEAR(report.pages.front().width_mm, 50.8, 1e-6);
    EXPECT_EQ(report.placements, 2u);
    EXPECT_EQ(report.count(Severity::Problem), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill), 1u);
    ASSERT_EQ(count(report, Rule::RgbFill, "copy"), 1u);
    EXPECT_EQ(report.findings.front().source, "original");
    EXPECT_EQ(json(report), json(inspect(*doc)));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    doc.reset();
    EXPECT_NE(json(report).find("\"clean\":false"), std::string::npos);
}

TEST_F(PreflightReportTest, DocumentInksAreGroupedWithoutCountingUnusedPlates)
{
    load(R"svg(<defs>
        <linearGradient id="paper" proof:ink="Sun" proof:ink-alternate="#ff8800" proof:ink-tint=".1"/>
        <linearGradient id="solid" proof:ink="Sun" proof:ink-alternate="#ff8800"/>
        <linearGradient id="sunset" proof:ink="Sun" proof:ink-alternate="#ff3300"/>
        <linearGradient id="other" proof:ink=" sun " proof:ink-alternate="#ff8800"/>
        <linearGradient id="empty" proof:ink="SUN" proof:ink-tint="2"/>
        <linearGradient id="key" proof:ink="BLACK" proof:ink-alternate="#202020"/>
    </defs>)svg");
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const report = inspect(*doc);
    ASSERT_EQ(report.findings.size(), 4u);
    EXPECT_EQ(report.spot_paints, 0u);
    EXPECT_EQ(count(report, Rule::InkConflict), 1u);
    EXPECT_EQ(count(report, Rule::SimilarInkNames), 2u);
    EXPECT_EQ(count(report, Rule::InkDefinition), 1u);
    EXPECT_EQ(report.count(Severity::Warning), 3u);
    EXPECT_EQ(report.count(Severity::NotChecked), 1u);
    auto const &issue = report.findings.front();
    EXPECT_EQ(issue.inks, std::vector<std::string>{"Sun"});
    EXPECT_EQ(issue.definitions, (std::vector<std::string>{"paper", "solid", "sunset"}));
    EXPECT_NE(describe(issue).find("sunset"), std::string::npos);
    for (auto const &finding : report.findings) {
        EXPECT_TRUE(finding.object.empty());
        EXPECT_FALSE(finding.page);
        if (finding.rule == Rule::SimilarInkNames) EXPECT_EQ(finding.inks.size(), 2u);
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());

    doc->getObjectById("sunset")->getRepr()->setAttribute("proof:ink-alternate", "#ff8800");
    EXPECT_EQ(count(inspect(*doc), Rule::InkConflict), 0u);
    EXPECT_EQ(count(report, Rule::InkConflict), 1u);
}

TEST_F(PreflightReportTest, InvalidAndRecolouredStopsDoNotMakeAnExtraPlate)
{
    load(R"svg(<defs>
        <linearGradient id="ramp">
            <stop id="old" stop-color="blue" proof:ink="S" proof:ink-alternate="#ff0000"/>
            <stop id="full" offset="1" stop-color="blue" proof:ink="S" proof:ink-alternate="#0000ff"/>
        </linearGradient>
        <linearGradient id="unknown" proof:ink="s"/>
    </defs>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::InkConflict), 0u);
    EXPECT_EQ(count(report, Rule::SimilarInkNames), 0u);
    EXPECT_EQ(count(report, Rule::InkDefinition), 1u);
}

TEST_F(PreflightReportTest, PageIntersectionsAndClips)
{
    load(R"svg(<defs>
        <view id="front" viewBox="0 0 192 96"/>
        <view id="back" viewBox="224 0 80 96" inkscape:bleed="4"/>
        <clipPath id="clip"><rect width="72" height="80"/></clipPath>
      </defs>
      <rect id="spans" x="187" y="12" width="44" height="9" fill="red"/>
      <rect id="margin" x="221" y="40" width="1" height="4" fill="red"/>
      <g clip-path="url(#clip)">
        <rect id="removed" x="248" width="20" height="44" fill="#f00"/>
        <rect id="cut" x="10" width="248" height="20" fill="#eee"/>
      </g>
      <rect id="gap" x="192" y="8" width="26" height="8" fill="blue"/>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(report.placements, 3u);
    EXPECT_EQ(count(report, Rule::RgbFill, "spans"), 2u);
    EXPECT_EQ(count(report, Rule::RgbFill, "margin"), 1u);
    EXPECT_EQ(count(report, Rule::RgbFill, "cut"), 1u);
    EXPECT_EQ(count(report, Rule::BleedQuestion), 1u);
    EXPECT_EQ(count(report, Rule::BleedQuestion, "spans"), 1u);
    EXPECT_EQ(count(report, Rule::RgbFill, "gap"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "removed"), 0u);
}

TEST_F(PreflightReportTest, InnerViewportHidesOverhangs)
{
    load(R"svg(<svg id="frame" x="140" y="16" width="36" height="22" viewBox="0 0 18 11">
        <rect id="cross" x="12" width="20" height="9" fill="red"/>
        <rect id="outside" x="-28" width="10" height="8" fill="blue"/>
      </svg>)svg");
    auto report = inspect(*doc);
    EXPECT_EQ(report.placements, 1u);
    EXPECT_EQ(count(report, Rule::RgbFill, "outside"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "cross"), 1u);
    EXPECT_EQ(count(report, Rule::BleedQuestion), 0u);
    doc->getObjectById("frame")->setAttribute("overflow", "visible");
    doc->ensureUpToDate();
    report = inspect(*doc);
    EXPECT_EQ(report.placements, 2u);
    EXPECT_EQ(count(report, Rule::RgbFill, "outside"), 1u);
    EXPECT_EQ(count(report, Rule::BleedQuestion, "cross"), 1u);
}

TEST_F(PreflightReportTest, TopmostFillUpgradesQuestionAndHonoursExportChoice)
{
    auto const layers = R"svg(<rect id="paper" x="-3" width="50" height="40" fill="#fff"/>
        <rect id="colour" x="-2" y="8" width="30" height="16" fill="#08f"/>)svg";
    load(layers);
    auto report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::BleedQuestion), 0u);
    EXPECT_EQ(count(report, Rule::SolidCrossing, "colour"), 1u);
    load(std::string(R"svg(<defs><view id="page" viewBox="0 0 192 96" inkscape:bleed="4"/></defs>)svg") + layers);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    report = inspect(*doc);
    ASSERT_TRUE(report.pages.at(0).bleed);
    EXPECT_TRUE(report.pages.at(0).bleed_included);
    EXPECT_EQ(count(report, Rule::SolidCrossing), 0u);
    Policy plan;
    plan.include_page_bleed = false;
    report = inspect(*doc, plan);
    EXPECT_TRUE(report.pages.at(0).bleed);
    EXPECT_FALSE(report.pages.at(0).bleed_included);
    EXPECT_EQ(count(report, Rule::BleedOmitted), 0u);
    EXPECT_EQ(count(report, Rule::SolidCrossingOmitted, "colour"), 1u);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(PreflightReportTest, AsymmetricBleedChecksOnlyUncoveredEdges)
{
    std::string const page = R"svg(<defs><view id="page" viewBox="0 0 192 96" inkscape:bleed="10 4 0 0"/></defs>)svg";
    auto check_left = [](Report const &report, char const *rule, char const *object) {
        ASSERT_TRUE(report.pages.at(0).bleed_included);
        ASSERT_EQ(report.findings.size(), 1u) << json(report);
        auto const &row = report.findings.front();
        EXPECT_STREQ(identifier(row.rule), rule);
        EXPECT_EQ(row.object, object);
        EXPECT_EQ(row.page, 1u);
        EXPECT_NE(json(report).find(R"("edge":"left")"), std::string::npos);
    };

    load(page + R"svg(<rect id="covered" x="20" y="-8" width="16" height="16" fill="device-cmyk(0 0 0 1)"/>)svg");
    EXPECT_TRUE(inspect(*doc).findings.empty());

    // The bounds overhang left, but x >= y + 2 throughout this parallelogram.
    // Its only real crossing is on the protected top edge.
    load(page + R"svg(<rect id="tilted" width="16" height="16" transform="matrix(1 0 1 1 -6 -8)"
                            fill="device-cmyk(0 0 0 1)"/>)svg");
    check_left(inspect(*doc), "check-unbled-edge", "tilted");
    Policy trim;
    trim.include_page_bleed = false;
    EXPECT_EQ(count(inspect(*doc, trim), Rule::SolidCrossingOmitted, "tilted"), 1u);

    // Both top and left cross this time. The left witness must supersede
    // the earlier bottom-edge question, even if top is examined first.
    load(page + R"svg(<rect id="paper" x="80" y="90" width="16" height="16" fill="device-cmyk(0 0 0 0)"/>
        <rect id="corner" x="-6" y="-8" width="16" height="16" fill="device-cmyk(0 0 0 1)"/>)svg");
    check_left(inspect(*doc), "fill-crosses-unbled-edge", "corner");
}

TEST_F(PreflightReportTest, FinalSizeChangesAdviceWithoutChangingStyle)
{
    load(R"svg(<g fill="none" stroke="#223344" stroke-width=".2">
        <path id="line" d="M4 5H22"/>
        <path id="gaps" d="M4 8H22" stroke-dasharray="1,3"/>
        <path id="disabled" d="M4 10H22" stroke-opacity="0"/>
      </g>
      <text id="small" x="40" y="50" font-size="5" font-family="sans-serif">Small</text>)svg");
    auto report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::ThinStroke), 1u);
    EXPECT_EQ(count(report, Rule::ThinStroke, "line"), 1u);
    EXPECT_EQ(count(report, Rule::StrokeUnknown, "gaps"), 1u);
    EXPECT_EQ(count(report, Rule::SmallType, "small"), 1u);
    EXPECT_EQ(count(report, Rule::RgbStroke), 2u);
    Policy policy;
    policy.output_scale = 2;
    report = inspect(*doc, policy);
    EXPECT_NEAR(report.pages.at(0).width_mm, 101.6, 1e-6);
    EXPECT_EQ(count(report, Rule::ThinStroke), 0u);
    EXPECT_EQ(count(report, Rule::StrokeUnknown), 0u);
    EXPECT_EQ(count(report, Rule::SmallType), 0u);
}

TEST_F(PreflightReportTest, UnpaintedLinesAndHiddenThinSegments)
{
    load(R"svg(<defs><clipPath id="lower"><rect x="0" y="20" width="40" height="50"/></clipPath></defs>
      <path id="straight" d="M10 20H90 M12 40H64Z" stroke="device-cmyk(0 0 0 1)"/>
      <path id="loop" d="M40 10L80 30H40L80 10Z" fill="blue"/>
      <path id="clipped" transform="scale(4 1)" d="M5 5H20V80" fill="none" stroke="black"
            stroke-width=".2" clip-path="url(#lower)"/>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::RgbFill, "straight"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "loop"), 1u);
    EXPECT_EQ(count(report, Rule::ThinStroke), 0u);
    EXPECT_EQ(count(report, Rule::StrokeUnknown, "clipped"), 1u);
}

TEST_F(PreflightReportTest, MissingSourcesAndIncompleteChecksStayDistinct)
{
    load(R"svg(<defs><mask id="mask"><rect width="100" height="70" fill="white"/></mask></defs>
      <use id="broken" xlink:href="#absent"/>
      <g mask="url(#mask)"><rect id="masked" width="32" height="32" fill="red"/></g>)svg");
    auto report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::MissingSource, "broken"), 1u);
    EXPECT_EQ(count(report, Rule::Effects, "masked"), 1u);
    EXPECT_EQ(report.count(Severity::Problem), 1u);
    EXPECT_GE(report.count(Severity::NotChecked), 1u);
    EXPECT_EQ(report.findings.front().severity, Severity::Problem);
}

TEST_F(PreflightReportTest, BadPolicyAndDepthLimit)
{
    std::string body;
    for (int i = 0; i < 135; ++i) body += "<g>";
    body += "<rect width='8' height='8' fill='red'/>";
    for (int i = 0; i < 135; ++i) body += "</g>";
    load(body);
    Policy policy;
    policy.output_scale = std::numeric_limits<double>::infinity();
    EXPECT_THROW(inspect(*doc, policy), std::invalid_argument);
    policy.output_scale = 1;
    policy.minimum_line_pt = 0;
    EXPECT_THROW(inspect(*doc, policy), std::invalid_argument);
    auto report = inspect(*doc);
    EXPECT_TRUE(report.truncated);
    EXPECT_EQ(count(report, Rule::Limits), 1u);
    EXPECT_EQ(report.count(Severity::NotChecked), 1u);
}
} // namespace
