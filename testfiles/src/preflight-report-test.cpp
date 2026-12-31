// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "doc-per-case-test.h"
#include "document.h"
#include "object/sp-object.h"
#include "preflight/report.h"
#include "ui/dialog/preflight-limits.h"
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
    EXPECT_TRUE(report.spot_inks.empty());
    EXPECT_FALSE(report.spot_inks_truncated);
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

TEST_F(PreflightReportTest, SpotInventoryFollowsPlacedPaintAndPageBleed)
{
    load(R"svg(<defs>
        <view id="front" viewBox="0 0 192 96"/>
        <view id="back" viewBox="224 0 80 96" inkscape:bleed="4"/>
        <clipPath id="clip"><rect width="72" height="80"/></clipPath>
        <linearGradient id="foil" inkscape:swatch="solid" proof:ink="Foil" proof:ink-alternate="#0000ff">
            <stop stop-color="blue"/></linearGradient>
        <linearGradient id="half" inkscape:swatch="solid" proof:ink="Foil" proof:ink-alternate="#0000ff"
                        proof:ink-tint=".5"><stop stop-color="#8080ff"/></linearGradient>
        <linearGradient id="lower" inkscape:swatch="solid" proof:ink="foil" proof:ink-alternate="#0000ff">
            <stop stop-color="blue"/></linearGradient>
        <linearGradient id="band" inkscape:swatch="solid" proof:ink="Band" proof:ink-alternate="#ff0000">
            <stop stop-color="red"/></linearGradient>
        <linearGradient id="unused" inkscape:swatch="solid" proof:ink="Unused" proof:ink-alternate="#ff0000">
            <stop stop-color="red"/></linearGradient>
        <linearGradient id="all" inkscape:swatch="solid" proof:ink="All" proof:ink-alternate="device-cmyk(1 1 1 1)">
            <stop stop-color="black"/></linearGradient>
        <linearGradient id="k" inkscape:swatch="solid" proof:ink="Black" proof:ink-alternate="device-cmyk(0 0 0 1)">
            <stop stop-color="black"/></linearGradient>
        <linearGradient id="pair">
            <stop proof:ink="Zed" proof:ink-alternate="#ff0000" stop-color="red"/>
            <stop offset="1" proof:ink="Foil" proof:ink-alternate="#0000ff" stop-color="blue"/>
        </linearGradient>
        <rect id="original" width="8" height="9" fill="url(#half)"/>
      </defs>
      <use x="234" y="8" xlink:href="#original"/>
      <rect x="187" y="24" width="44" height="10" fill="url(#pair)" stroke="url(#foil)"/>
      <rect x="34" y="12" width="10" height="10" fill="url(#half)"/>
      <g clip-path="url(#clip)">
        <rect x="10" y="40" width="248" height="12" fill="url(#lower)"/>
        <rect x="250" y="10" width="16" height="12" fill="url(#unused)"/>
      </g>
      <rect x="20" y="60" width="12" height="12" fill="url(#all)" stroke="url(#k)"/>
      <rect x="221" y="40" width="1" height="4" fill="url(#band)"/>
      <rect x="380" y="44" width="20" height="10" fill="url(#unused)"/>
      <rect x="16" y="12" width="10" height="10" visibility="hidden" fill="url(#unused)"/>
      <rect x="16" y="12" width="10" height="10" fill-opacity="0" fill="url(#unused)"/>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(report.spot_paints, 6u); // One ramp, even with two inks and two pages.
    ASSERT_EQ(report.spot_inks.size(), 4u);
    EXPECT_FALSE(report.spot_inks_truncated);
    auto const &inks = report.spot_inks;
    EXPECT_EQ(inks[0].name, "Band");
    EXPECT_EQ(inks[0].pages, std::vector<unsigned>{2});
    EXPECT_EQ(inks[1].name, "Foil");
    EXPECT_EQ(inks[1].pages, (std::vector<unsigned>{1, 2}));
    EXPECT_EQ(inks[2].name, "Zed");
    EXPECT_EQ(inks[2].pages, (std::vector<unsigned>{1, 2}));
    EXPECT_EQ(inks[3].name, "foil");
    EXPECT_EQ(inks[3].pages, std::vector<unsigned>{1});
    for (auto const &ink : inks) EXPECT_FALSE(ink.unplaced);
    Policy trimmed;
    trimmed.include_page_bleed = false;
    auto const second = inspect(*doc, trimmed);
    EXPECT_EQ(second.spot_paints, 5u);
    ASSERT_EQ(second.spot_inks.size(), 3u);
    EXPECT_EQ(second.spot_inks.front().name, "Foil");
}

TEST_F(PreflightReportTest, SourceCmykIsOptionalAndFlagsOnlyStrongerMixes)
{
    load(R"svg(<defs>
        <linearGradient id="process">
          <stop stop-color="device-cmyk(1 .5 1 .6)"/>
          <stop offset=".5" stop-color="device-cmyk(1 1 .75 1)"/>
          <stop offset="1" stop-color="device-cmyk(1 1 1 0)"/>
        </linearGradient>
        <rect id="source" width="20" height="20" fill="url(#process)"
              stroke-width="2" stroke="device-cmyk(1 .5 1 1)"/>
      </defs>
      <use id="visible" xlink:href="#source" x="12" y="8" opacity=".1"/>
      <use id="invisible" xlink:href="#source" x="40" y="8" opacity="0"/>
      <use id="outside" xlink:href="#source" x="210"/>
      <rect id="exact" x="70" y="10" width="8" height="9" fill="device-cmyk(.8 .9 .7 .6)"/>
      <rect id="over" x="84" y="10" width="8" height="9" fill="device-cmyk(1 1 1 .000001)"/>
      <text id="title" x="20" y="72" font-size="16" fill="device-cmyk(1 1 1 1)">Test</text>)svg");
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    Policy policy;
    EXPECT_EQ(policy.maximum_cmyk_percent, 0);
    auto const off = inspect(*doc, policy);
    EXPECT_EQ(count(off, Rule::HighCmykFill), 0u);
    EXPECT_EQ(count(off, Rule::HighCmykStroke), 0u);
    policy.maximum_cmyk_percent = 300;
    policy.output_scale = 2;
    auto const report = inspect(*doc, policy);
    EXPECT_EQ(count(report, Rule::HighCmykFill), 3u);
    EXPECT_EQ(count(report, Rule::HighCmykStroke), 1u);
    EXPECT_EQ(count(report, Rule::HighCmykFill, "exact"), 0u);
    auto check = [&](Rule rule, char const *id, double percent, char const *shown) {
        auto const row = std::ranges::find_if(report.findings, [&](auto const &f) {
            return f.rule == rule && f.object == id;
        });
        ASSERT_NE(row, report.findings.end()) << id;
        ASSERT_TRUE(row->value);
        EXPECT_EQ(row->severity, Severity::Warning);
        EXPECT_EQ(row->page, 1u);
        EXPECT_NEAR(row->value->low, percent, 1e-8);
        EXPECT_NEAR(row->value->high, percent, 1e-8);
        EXPECT_EQ(row->value->limit, 300);
        auto const message = describe(*row);
        EXPECT_NE(message.find(shown), std::string::npos) << message;
        EXPECT_NE(message.find("300%"), std::string::npos) << message;
    };
    check(Rule::HighCmykFill, "visible", 375, "375%");
    check(Rule::HighCmykStroke, "visible", 350, "350%");
    check(Rule::HighCmykFill, "over", 300.0001, "300.0001%");
    check(Rule::HighCmykFill, "title", 400, "400%");
    auto const data = json(report);
    EXPECT_NE(data.find(R"("maximum_cmyk_percent":300)"), std::string::npos);
    EXPECT_NE(data.find(R"("high-cmyk-fill")"), std::string::npos);
    EXPECT_NE(data.find(R"("high-cmyk-stroke")"), std::string::npos);
    EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
}

TEST_F(PreflightReportTest, SourceCmykMeshUsesTheStrongestAuthoredCornerOncePerPaint)
{
    // The centre is a transparent 350% corner. The 400% stop colours on
    // shared edges are ignored by the mesh reader and must not win.
    load(R"svg(<defs>
      <meshgradient id="grid" x="8" y="8" gradientUnits="userSpaceOnUse" type="bicubic">
        <meshrow><meshpatch>
          <stop path="l 20,0" stop-color="device-cmyk(0 0 0 1)"/>
          <stop path="l 0,20" stop-color="device-cmyk(1 1 1 0)"/>
          <stop path="l -20,0" stop-color="device-cmyk(1 1 .75 .75)" stop-opacity="0"/>
          <stop path="l" stop-color="device-cmyk(0 0 0 1)"/>
        </meshpatch><meshpatch>
          <stop path="l 20,0" stop-color="device-cmyk(1 1 1 1)"/>
          <stop path="l 0,20" stop-color="device-cmyk(0 0 1 1)"/>
          <stop path="l" stop-color="device-cmyk(0 0 0 1)"/>
        </meshpatch></meshrow>
        <meshrow><meshpatch>
          <stop path="l 0,20" stop-color="device-cmyk(1 1 1 1)"/>
          <stop path="l -20,0" stop-color="device-cmyk(1 0 1 1)"/>
          <stop path="l" stop-color="device-cmyk(0 0 0 1)"/>
        </meshpatch><meshpatch>
          <stop path="l 0,20" stop-color="device-cmyk(1 1 1 1)"/>
          <stop path="l" stop-color="device-cmyk(1 0 1 1)"/>
        </meshpatch></meshrow>
      </meshgradient>
      <meshgradient id="alias" xlink:href="#grid" gradientTransform="translate(64 0)"/>
      </defs>
      <rect id="face" x="8" y="8" width="40" height="40" fill="url(#grid)" opacity=".1"/>
      <rect id="line" x="72" y="8" width="40" height="40" fill="none" stroke="url(#alias)" stroke-width="2"/>
      <rect id="silent" x="8" y="8" width="40" height="40" fill="url(#grid)" fill-opacity="0"/>)svg");
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    Policy policy;
    auto const off = inspect(*doc, policy);
    EXPECT_EQ(count(off, Rule::PaintUnknown, "face"), 1u);
    EXPECT_EQ(count(off, Rule::PaintUnknown, "line"), 1u);
    EXPECT_EQ(count(off, Rule::HighCmykFill), 0u);
    EXPECT_EQ(count(off, Rule::HighCmykStroke), 0u);

    policy.maximum_cmyk_percent = 300;
    auto const report = inspect(*doc, policy);
    EXPECT_EQ(count(report, Rule::PaintUnknown), 0u);
    EXPECT_EQ(count(report, Rule::HighCmykFill), 1u);
    EXPECT_EQ(count(report, Rule::HighCmykStroke), 1u);
    for (auto const &row : report.findings) {
        if (row.rule != Rule::HighCmykFill && row.rule != Rule::HighCmykStroke) continue;
        EXPECT_EQ(row.object, row.rule == Rule::HighCmykFill ? "face" : "line");
        EXPECT_EQ(row.severity, Severity::Warning);
        ASSERT_TRUE(row.value);
        EXPECT_EQ(row.value->low, 350);
        EXPECT_EQ(row.value->high, 350);
        EXPECT_EQ(row.value->limit, 300);
    }
    policy.maximum_cmyk_percent = 350;
    auto const exact = inspect(*doc, policy);
    EXPECT_EQ(count(exact, Rule::HighCmykFill), 0u);
    EXPECT_EQ(count(exact, Rule::HighCmykStroke), 0u);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
}

TEST_F(PreflightReportTest, SourceCmykChecksOnlyPaintedTextSpans)
{
    load(R"svg(<g fill="device-cmyk(1 1 1 1)" font-family="sans-serif" font-size="12">
      <text id="story" x="10" y="25"><tspan id="first">H</tspan>
        <tspan opacity="0">HH</tspan>
        <tspan visibility="hidden">H</tspan>
        <tspan display="none">H</tspan>
        <tspan fill-opacity="0">H</tspan>
        <tspan opacity="0"><tspan visibility="visible" stroke="device-cmyk(1 1 1 1)">HH</tspan></tspan>
        <tspan visibility="hidden"><tspan id="override" visibility="visible">H</tspan></tspan>
        <tspan id="last">H</tspan></text>
      <text id="root" x="10" y="48" visibility="hidden">HH<tspan id="shown" visibility="visible">H</tspan></text>
      <text id="silent" x="10" y="68"><tspan opacity="0">HH</tspan></text>
      <text id="hidden" x="10" y="85" visibility="hidden">HH</text>
    </g>)svg");
    Policy policy;
    policy.maximum_cmyk_percent = 300;
    auto const report = inspect(*doc, policy);
    EXPECT_EQ(report.text_objects, 2u);
    EXPECT_EQ(report.placements, 2u);
    EXPECT_EQ(count(report, Rule::HighCmykFill), 4u);
    EXPECT_EQ(count(report, Rule::HighCmykStroke), 0u);
    auto check = [&](char const *object, char const *source) {
        auto const row = std::ranges::find_if(report.findings, [&](auto const &f) {
            return f.rule == Rule::HighCmykFill && f.object == object && f.source == source;
        });
        ASSERT_NE(row, report.findings.end()) << source;
        ASSERT_TRUE(row->value);
        EXPECT_EQ(row->value->high, 400);
        EXPECT_EQ(row->page, 1u);
    };
    check("story", "first");
    check("story", "override");
    check("story", "last");
    check("root", "shown");
}

TEST_F(PreflightReportTest, TextSpanOpacityNamesEachPaintedSourceAndItsClone)
{
    load(R"svg(<g font-family="sans-serif" font-size="12" fill="device-cmyk(0 0 0 1)">
      <text id="story" x="10" y="20" opacity=".6" style="mix-blend-mode:multiply">A<tspan id="partial" x="25 40" opacity=".5">HH</tspan>
        <tspan opacity=".25"><tspan id="nested" opacity="1">B</tspan></tspan>
        <tspan opacity=".5" visibility="hidden">C</tspan>
        <tspan opacity="0"><tspan opacity=".5">D</tspan></tspan>
        <tspan opacity=".5" fill="none">E</tspan></text>
      <use id="copy" y="30" xlink:href="#story"/>
      <text id="controls" x="10" y="80" opacity=".4">F<tspan fill-opacity=".5">G</tspan>
        <tspan opacity=".5">J<tspan opacity=".5">K</tspan></tspan>
        <tspan fill="none" stroke="device-cmyk(0 0 0 1)" stroke-opacity=".5">H</tspan></text>
    </g>)svg");
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const report = inspect(*doc);
    ASSERT_EQ(count(report, Rule::TextSpanOpacity), 4u) << json(report);
    for (auto object : {"story", "copy"}) {
        for (auto source : {"partial", "nested"}) {
            auto const row = std::ranges::find_if(report.findings, [&](auto const &f) {
                return f.rule == Rule::TextSpanOpacity && f.object == object && f.source == source;
            });
            ASSERT_NE(row, report.findings.end()) << object << " / " << source;
            EXPECT_EQ(row->severity, Severity::NotChecked);
            EXPECT_EQ(row->page, 1u);
            EXPECT_FALSE(row->value);
            EXPECT_FALSE(describe(*row).empty());
        }
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(PreflightReportTest, TextSpanOpacityIncludesAnIndependentlyPaintedUnderline)
{
    load(R"svg(<g font-family="sans-serif" font-size="12" fill="none" stroke="none">
      <text id="blended" x="10" y="20" style="mix-blend-mode:multiply">
        <tspan id="line" opacity=".5" style="text-decoration-line:underline;text-decoration-fill:red">HH</tspan>
        <tspan id="blank" opacity=".5">KK</tspan>
      </text>
      <text id="ordinary" x="10" y="42">
        <tspan opacity=".5" style="text-decoration-line:underline;text-decoration-fill:red">HH</tspan>
      </text>
    </g>)svg");
    auto const report = inspect(*doc);
    ASSERT_EQ(count(report, Rule::TextSpanOpacity), 1u) << json(report);
    auto const row = std::ranges::find_if(report.findings, [](auto const &f) {
        return f.rule == Rule::TextSpanOpacity;
    });
    ASSERT_NE(row, report.findings.end());
    EXPECT_EQ(row->object, "blended");
    EXPECT_EQ(row->source, "line");
    EXPECT_EQ(row->severity, Severity::NotChecked);
}

TEST_F(PreflightReportTest, TextSpanOpacityIncludesAnUnderlinedBlank)
{
    load(R"svg(<g font-family="sans-serif" font-size="12" fill="device-cmyk(0 0 0 1)" xml:space="preserve">
      <text id="story" x="10" y="20" style="mix-blend-mode:multiply">A<tspan opacity=".5"><tspan
        id="line" fill="none" proof:font-missing="UnusedFont"
        style="text-decoration-line:underline;text-decoration-fill:red">    </tspan><tspan
        id="empty" fill="red">  </tspan><tspan opacity="0" text-decoration="underline">  </tspan></tspan>B</text>
      <use id="copy" y="24" xlink:href="#story"/>
      <text id="simple" x="10" y="72">A<tspan opacity=".5" text-decoration="underline">    </tspan>B</text>
    </g>)svg");
    auto const report = inspect(*doc);
    ASSERT_EQ(count(report, Rule::TextSpanOpacity), 2u) << json(report);
    for (auto id : {"story", "copy"}) {
        EXPECT_TRUE(std::ranges::any_of(report.findings, [&](auto const &f) {
            return f.rule == Rule::TextSpanOpacity && f.object == id && f.source == "line" &&
                   f.page == 1 && f.severity == Severity::NotChecked;
        })) << json(report);
    }
    EXPECT_EQ(count(report, Rule::MissingFont), 0u);
    EXPECT_FALSE(std::ranges::any_of(report.findings, [](auto const &f) { return f.source == "empty"; }));
}

TEST_F(PreflightReportTest, SourceCmykLimitIsAWholePercentage)
{
    Policy policy;
    for (double value : {0., 1., 250., 400.}) {
        policy.maximum_cmyk_percent = value;
        EXPECT_TRUE(policy.valid());
    }
    for (double value : {-1., .1, 250.1, 401., std::numeric_limits<double>::infinity(),
                         std::numeric_limits<double>::quiet_NaN()}) {
        policy.maximum_cmyk_percent = value;
        EXPECT_FALSE(policy.valid());
    }
}

TEST_F(PreflightReportTest, SpotGradientCopyNeedsAreaInsideItsClip)
{
    load(R"svg(<defs>
        <view id="front" viewBox="0 0 192 96"/>
        <view id="back" viewBox="224 0 100 96"/>
        <linearGradient id="ramp">
            <stop proof:ink="Foil" proof:ink-alternate="#ff0000" stop-color="red"/>
            <stop offset="1" stop-color="blue"/>
        </linearGradient>
        <rect id="original" width="40" height="20" fill="url(#ramp)"/>
        <clipPath id="clip"><rect x="20" width="40" height="60"/></clipPath>
      </defs>
      <use id="right" xlink:href="#original" x="60" y="8" clip-path="url(#clip)"/>
      <use id="bottom" xlink:href="#original" x="24" y="60" clip-path="url(#clip)"/>
      <use id="hidden" xlink:href="#original" x="24" y="8" visibility="hidden"/>
      <use id="clear" xlink:href="#original" x="24" y="8" opacity="0"/>
      <use id="sliver" xlink:href="#original" transform="translate(224 0)"
           x="59.99" y="8" clip-path="url(#clip)"/>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(report.placements, 1u);
    EXPECT_EQ(report.spot_paints, 1u);
    ASSERT_EQ(report.spot_inks.size(), 1u);
    EXPECT_EQ(report.spot_inks.front().name, "Foil");
    EXPECT_EQ(report.spot_inks.front().pages, std::vector<unsigned>{2});
    EXPECT_EQ(count(report, Rule::RgbFill, "sliver"), 1u);
    EXPECT_EQ(count(report, Rule::RgbFill), 1u);
}

TEST_F(PreflightReportTest, ClipEdgeKeepsEffectsAndUnresolvedCopies)
{
    load(R"svg(<defs>
        <clipPath id="clip"><rect width="60" height="90"/></clipPath>
        <mask id="mask"><rect width="140" height="90" fill="white"/></mask>
        <rect id="source" width="40" height="20" fill="red"/>
        <rect id="broken" width="40" height="20" fill="red" stroke="url(#absent)"/>
      </defs>
      <g clip-path="url(#clip)">
        <use id="masked" xlink:href="#source" x="60" y="8" mask="url(#mask)"/>
        <use id="line" xlink:href="#broken" x="60" y="40"/>
        <use id="missing" xlink:href="#absent"/>
      </g>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::Effects, "masked"), 1u);
    EXPECT_EQ(count(report, Rule::RgbFill, "masked"), 1u);
    EXPECT_EQ(count(report, Rule::PaintUnknown, "line"), 1u);
    EXPECT_EQ(count(report, Rule::MissingSource, "missing"), 1u);
}

TEST_F(PreflightReportTest, SpotInventoryKeepsUnplacedSourcesSeparateFromPages)
{
    // A disjoint mask gives the placement no usable bounds. Its source
    // already receives the effects finding on page zero.
    load(R"svg(<defs>
        <mask id="away" maskContentUnits="userSpaceOnUse"><rect x="120" width="24" height="12" fill="white"/></mask>
        <linearGradient id="plate" inkscape:swatch="solid" proof:ink="Ink" proof:ink-alternate="#ff0000">
          <stop stop-color="red"/></linearGradient>
      </defs>
      <rect id="masked" x="12" y="6" width="16" height="12" mask="url(#away)" fill="url(#plate)"/>
      <text x="24" y="48" font-family="sans-serif" font-size="12" fill="url(#plate)">One<tspan> more</tspan></text>)svg");
    auto const report = inspect(*doc);
    EXPECT_TRUE(std::ranges::any_of(report.findings, [](auto const &f) {
        return f.rule == Rule::Effects && !f.page && f.object == "masked";
    }));
    ASSERT_EQ(report.spot_inks.size(), 1u);
    EXPECT_TRUE(report.spot_inks.front().unplaced);
    EXPECT_EQ(report.spot_inks.front().pages, std::vector<unsigned>{1});
}

// Two placements of one ramp give the same set of (ink, page) pairs.
// Keep the ordinary RGB warning last to catch premature termination.
std::string inventory_ramp(unsigned inks, unsigned pages, bool extra = false)
{
    std::string src = "<defs>";
    for (unsigned i = 0; i < pages; ++i) {
        src += "<view id='page-" + std::to_string(i) + "' viewBox='" + std::to_string(16 * i) + " 0 12 96'/>";
    }
    src += "<linearGradient id='ramp'>";
    for (unsigned i = 0; i < inks; ++i) {
        auto const n = std::to_string(1000 + i);
        src += "<stop offset='." + n + "' proof:ink='Ink-" + n + "' proof:ink-alternate='#ff0000' stop-color='red'/>";
    }
    src += R"svg(</linearGradient>
        <linearGradient id="more" inkscape:swatch="solid" proof:ink="More" proof:ink-alternate="#ff0000">
          <stop stop-color="red"/></linearGradient></defs>
        <rect width="400" height="12" y="10" fill="url(#ramp)"/>
        <rect width="400" height="12" y="30" fill="url(#ramp)"/>)svg";
    if (extra) src += R"svg(<rect width="8" height="12" y="48" fill="url(#more)"/>)svg";
    return src + R"svg(<rect id="last" width="8" height="12" y="66" fill="red"/>)svg";
}

TEST_F(PreflightReportTest, SpotInventoryCountsOnlyDistinctPairsAgainstTheLimit)
{
    for (unsigned inks : {200u, 201u}) {
        SCOPED_TRACE(inks);
        load(inventory_ramp(inks, 25));
        auto const report = inspect(*doc);
        ASSERT_EQ(report.pages.size(), 25u);
        ASSERT_EQ(report.spot_inks.size(), inks);
        EXPECT_EQ(report.spot_paints, 2u);
        EXPECT_EQ(report.spot_inks_truncated, inks > 200);
        EXPECT_FALSE(report.truncated);
        EXPECT_EQ(count(report, Rule::RgbFill, "last"), 1u);
        std::size_t pairs = 0;
        for (auto const &ink : report.spot_inks) {
            pairs += ink.pages.size();
            EXPECT_TRUE(std::ranges::is_sorted(ink.pages));
            EXPECT_TRUE(std::adjacent_find(ink.pages.begin(), ink.pages.end()) == ink.pages.end());
        }
        EXPECT_EQ(pairs, 5000u);
    }
}

TEST_F(PreflightReportTest, SpotInventoryLimitsNamesWithoutStoppingOtherChecks)
{
    load(inventory_ramp(256, 1, true));
    auto const report = inspect(*doc);
    EXPECT_EQ(report.spot_paints, 3u);
    EXPECT_EQ(report.spot_inks.size(), 256u);
    EXPECT_TRUE(report.spot_inks_truncated);
    EXPECT_FALSE(report.truncated);
    EXPECT_EQ(count(report, Rule::RgbFill, "last"), 1u);

    // Never split a name. A later short one can still fit.
    load("<defs><linearGradient id='wide' inkscape:swatch='solid' proof:ink='" + std::string(65537, 'X') +
         R"svg(' proof:ink-alternate='#ff0000'><stop stop-color='red'/></linearGradient>
         <linearGradient id="short" inkscape:swatch="solid" proof:ink="A" proof:ink-alternate="#ff0000">
           <stop stop-color="red"/></linearGradient></defs>
         <rect width="12" height="16" fill="url(#wide)" stroke="url(#short)"/>)svg");
    auto const names = inspect(*doc);
    ASSERT_EQ(names.spot_inks.size(), 1u);
    EXPECT_EQ(names.spot_inks.front().name, "A");
    EXPECT_TRUE(names.spot_inks_truncated);
    EXPECT_FALSE(names.truncated);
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

TEST_F(PreflightReportTest, GroupBlendFollowsEachPlacementAndThePagesItPaints)
{
    load(R"svg(<defs>
      <view id="front" viewBox="0 0 192 96"/>
      <view id="back" viewBox="224 0 80 96"/>
      <clipPath id="left"><rect width="8" height="96"/></clipPath>
      <clipPath id="wide"><rect width="160" height="96"/></clipPath>
      <g id="source" opacity=".5">
        <rect width="90" height="50" fill="cyan"/>
        <g clip-path="url(#wide)">
          <rect style="mix-blend-mode:multiply" x="12" width="76" height="20"/>
          <rect style="mix-blend-mode:screen" x="14" width="70" height="30"/>
        </g>
      </g>
    </defs>
    <use id="first" xlink:href="#source"/>
    <use id="both" xlink:href="#source" x="160"/>
    <use id="second" xlink:href="#source" x="240"/>
    <use id="off" xlink:href="#source" x="600"/>
    <use id="cropped" xlink:href="#source" clip-path="url(#left)"/>
    <use id="hidden" xlink:href="#source" display="none"/>
    <use id="transparent" xlink:href="#source" opacity="0"/>)svg");
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const report = inspect(*doc);
    ASSERT_EQ(count(report, Rule::GroupBlendIsolation), 4u) << json(report);
    auto const check = [&](std::string const &id, unsigned page) {
        EXPECT_EQ(std::ranges::count_if(report.findings, [&](auto const &f) {
            return f.rule == Rule::GroupBlendIsolation && f.severity == Severity::Warning &&
                   f.object == id && f.source == "source" && f.page == page;
        }), 1);
    };
    check("first", 1);
    check("both", 1);
    check("both", 2);
    check("second", 2);
    EXPECT_NE(json(report).find("\"group-blend-isolation\""), std::string::npos);
    EXPECT_EQ(json(report), json(inspect(*doc)));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(PreflightReportTest, GroupBlendStopsAtIsolationAndSkipsUnpaintedArt)
{
    load(R"svg(<defs>
      <mask id="mask"><rect width="80" height="60" fill="white"/></mask>
      <filter id="blur"><feGaussianBlur stdDeviation="1"/></filter>
      <rect id="blend" width="65" height="40" style="mix-blend-mode:multiply"/>
    </defs>
    <g id="plain"><use xlink:href="#blend"/></g>
    <g id="opted" style="isolation:isolate" opacity=".5"><use xlink:href="#blend"/></g>
    <g id="masked" opacity=".5" mask="url(#mask)"><use xlink:href="#blend"/></g>
    <g id="own" opacity=".5" style="mix-blend-mode:screen"><use xlink:href="#blend"/></g>
    <g id="protected" opacity=".5">
      <g style="isolation:isolate"><use xlink:href="#blend"/></g>
      <g filter="url(#blur)"><use xlink:href="#blend"/></g>
      <g mask="url(#mask)"><use xlink:href="#blend"/></g>
      <rect style="mix-blend-mode:screen" width="30" height="30" visibility="hidden"/>
      <rect style="mix-blend-mode:screen" width="30" height="30" fill="none"/>
      <rect style="mix-blend-mode:screen" width="30" height="30" fill-opacity="0"/>
      <rect width="30" height="30"/>
    </g>
    <use id="copy" opacity=".9" xlink:href="#blend"/>
    <g id="outer" opacity=".6">
      <g style="isolation:isolate;mix-blend-mode:multiply">
        <g id="inner" opacity=".7"><use xlink:href="#blend"/></g>
        <rect width="15" height="10"/>
      </g>
    </g>)svg");
    auto const report = inspect(*doc);
    ASSERT_EQ(count(report, Rule::GroupBlendIsolation), 3u) << json(report);
    for (auto id : {"copy", "outer", "inner"}) {
        EXPECT_EQ(count(report, Rule::GroupBlendIsolation, id), 1u) << id;
    }
}

TEST_F(PreflightReportTest, KnockoutNamesThePlacementOncePerAffectedPage)
{
    load(R"svg(<defs>
      <view id="front" viewBox="0 0 192 96"/>
      <view id="back" viewBox="224 0 80 96"/>
      <clipPath id="left"><rect width="18" height="96"/></clipPath>
      <g id="source" proof:knockout="on" opacity=".8">
        <g><rect width="35" height="15"/><rect width="44" height="12"/></g>
        <rect x="20" width="22" height="20" opacity=".5"/>
        <rect x="22" width="12" height="10"/>
      </g>
    </defs>
    <use id="first" xlink:href="#source"/>
    <use id="second" xlink:href="#source" x="236"/>
    <use id="third" xlink:href="#source" x="2048"/>
    <use id="clipped" xlink:href="#source" clip-path="url(#left)"/>
    <use id="hidden" xlink:href="#source" display="none"/>
    <use id="transparent" xlink:href="#source" opacity="0"/>
    <g id="outer" proof:knockout="on">
       <use id="nested" xlink:href="#source" x="80"/>
       <rect x="95" width="20" height="30"/>
    </g>
    <g id="split" proof:knockout="on">
      <rect width="18" height="15"/><rect x="235" width="18" height="15"/>
      <rect width="20" height="18" visibility="hidden"/>
    </g>
    <g proof:knockout="neutral"><rect width="9" height="15"/><rect width="13" height="15"/></g>)svg");
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const report = inspect(*doc);
    ASSERT_EQ(count(report, Rule::KnockoutGroup), 4u) << json(report);
    auto const check = [&](std::string const &id, std::string const &source, unsigned page) {
        EXPECT_EQ(std::ranges::count_if(report.findings, [&](auto const &f) {
            return f.rule == Rule::KnockoutGroup && f.severity == Severity::Warning && f.object == id &&
                   f.source == source && f.page == page;
        }), 1);
    };
    check("first", "source", 1);
    check("second", "source", 2);
    check("nested", "source", 1);
    check("outer", "outer", 1);
    EXPECT_NE(json(report).find("\"knockout-group\""), std::string::npos);
    EXPECT_EQ(json(report), json(inspect(*doc)));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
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

TEST_F(PreflightReportTest, ObliqueInnerViewportExcludesEmptyPageCorners)
{
    load(R"svg(<defs>
        <view id="left" viewBox="0 0 100 96"/>
        <view id="right" viewBox="100 0 92 96"/>
        <g id="art">
          <svg id="frame" x="3" y="7" width="20" height="20" viewBox="0 0 10 10">
            <rect x="-20" y="-20" width="50" height="50" fill="red"/>
          </svg>
        </g>
      </defs>
      <use id="outside" xlink:href="#art" transform="matrix(1 1 -1 1 -6 -41)"/>
      <use id="touch" xlink:href="#art" transform="matrix(1 1 -1 1 -6 -40)"/>
      <use id="sliver" xlink:href="#art" transform="matrix(1 1 -1 1 -6 -39.875)"/>
      <use id="split" xlink:href="#art" transform="matrix(1 1 -1 1 94 -41)"/>)svg");
    // The first viewport's outer box reaches (10,9), but its nearest
    // edge is x+y=-1. The next two edges are at zero and one eighth.
    auto report = inspect(*doc);
    ASSERT_EQ(report.pages.size(), 2u);
    EXPECT_EQ(report.placements, 2u);
    EXPECT_EQ(count(report, Rule::RgbFill, "outside"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "touch"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "sliver"), 1u);
    EXPECT_EQ(count(report, Rule::RgbFill, "split"), 1u);
    for (auto const &row : report.findings) {
        if (row.rule == Rule::RgbFill) EXPECT_EQ(row.page, 1u);
    }
    doc->getObjectById("frame")->setAttribute("overflow", "visible");
    doc->ensureUpToDate();
    report = inspect(*doc);
    EXPECT_EQ(report.placements, 4u);
    EXPECT_EQ(count(report, Rule::RgbFill, "split"), 2u);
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

TEST_F(PreflightReportTest, CustomBleedOnBarePageIncludesThePrintedBand)
{
    // Later artwork in the band is clear of this solid crossing.
    load(R"svg(<rect id="edge" x="-2" y="8" width="32" height="12" fill="device-cmyk(0 0 0 1)"/>
        <rect id="band" x="-15" y="32" width="4" height="8" fill="blue"/>
        <rect id="beyond" x="-22" y="32" width="4" height="8" fill="red"/>)svg");
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    Policy plan;
    plan.custom_bleed_pt = {3, 6, 9, 12};
    // Custom amounts saved beside an active document choice are dormant.
    auto const original = inspect(*doc, plan);
    EXPECT_EQ(json(original), json(inspect(*doc)));
    EXPECT_EQ(count(original, Rule::SolidCrossing, "edge"), 1u);
    EXPECT_EQ(count(original, Rule::RgbFill), 0u);

    plan.include_page_bleed = false;
    auto const report = inspect(*doc, plan);
    ASSERT_EQ(report.pages.size(), 1u);
    EXPECT_FALSE(report.pages[0].bleed);
    EXPECT_TRUE(report.pages[0].bleed_included);
    EXPECT_EQ(report.placements, 2u);
    ASSERT_EQ(report.findings.size(), 1u) << json(report);
    EXPECT_EQ(count(report, Rule::RgbFill, "band"), 1u);
    EXPECT_NE(json(report).find(R"("custom_bleed_pt":{"top":3,"right":6,"bottom":9,"left":12})"), std::string::npos);

    plan.custom_bleed_pt = {};
    auto const trim = inspect(*doc, plan);
    EXPECT_FALSE(trim.pages[0].bleed_included);
    EXPECT_EQ(json(trim).find("custom_bleed_pt"), std::string::npos);
    EXPECT_EQ(count(trim, Rule::SolidCrossing, "edge"), 1u);
    EXPECT_EQ(count(trim, Rule::RgbFill), 0u);
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_FALSE(doc->isModifiedSinceSave());
}

TEST_F(PreflightReportTest, CustomBleedUsesPointsOnAScaledShiftedPage)
{
    // Each user unit is 1.5 pt. The back page with the override spans
    // x = 152..244 and y = 6..46 in these coordinates.
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(<svg xmlns="http://www.w3.org/2000/svg"
        width="192" height="96" viewBox="0 0 96 48">
        <defs><view id="front" viewBox="0 0 96 48"/><view id="back" viewBox="160 8 80 32"/></defs>
        <g fill="blue">
          <rect id="left" x="152.25" y="10" width="1" height="1"/>
          <rect id="top" x="170" y="6.25" width="1" height="1"/>
          <rect id="right" x="242.75" y="20" width="1" height="1"/>
          <rect id="bottom" x="190" y="44.75" width="1" height="1"/>
          <rect id="beyond" x="150.75" y="15" width="1" height="1"/>
        </g></svg>)svg"));
    ASSERT_TRUE(doc);
    EXPECT_EQ(inspect(*doc).placements, 0u);
    Policy plan;
    plan.include_page_bleed = false;
    plan.custom_bleed_pt = {3, 6, 9, 12};
    for (double scale : {1., 2.}) {
        plan.output_scale = scale;
        auto const report = inspect(*doc, plan);
        ASSERT_EQ(report.pages.size(), 2u);
        EXPECT_NEAR(report.pages[1].width_mm, 120 * 25.4 / 72 * scale, 1e-6);
        EXPECT_EQ(report.placements, 4u);
        ASSERT_EQ(report.findings.size(), 4u) << json(report);
        for (auto id : {"left", "top", "right", "bottom"}) EXPECT_EQ(count(report, Rule::RgbFill, id), 1u);
        for (auto const &row : report.findings) EXPECT_EQ(row.page, 2u);
    }
}

TEST_F(PreflightReportTest, ShiftedViewBoxKeepsCustomBleedOnTheIntendedPage)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(<svg xmlns="http://www.w3.org/2000/svg"
        width="192" height="96" viewBox="-24 64 96 48">
        <defs><view id="front" viewBox="-24 64 96 48"/><view id="back" viewBox="104 72 80 32"/></defs>
        <g transform="translate(104 72)" fill="blue">
          <rect id="inside" x="10" y="10" width="4" height="4"/>
          <rect id="left" x="-7.5" y="10" width="1" height="4"/>
          <rect id="beyond" x="-9.5" y="20" width="1" height="4"/>
        </g></svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const trim = inspect(*doc);
    EXPECT_EQ(trim.placements, 1u);
    EXPECT_EQ(count(trim, Rule::RgbFill, "inside"), 1u);
    Policy plan;
    plan.include_page_bleed = false;
    plan.custom_bleed_pt = {0, 0, 0, 12}; // 8 user units.
    auto const result = inspect(*doc, plan);
    EXPECT_EQ(result.placements, 2u) << json(result);
    EXPECT_EQ(count(result, Rule::RgbFill, "left"), 1u);
    EXPECT_EQ(count(result, Rule::RgbFill, "beyond"), 0u);
    for (auto const &row : result.findings) EXPECT_EQ(row.page, 2u);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
}

TEST_F(PreflightReportTest, CustomBleedCanExposeOnePreviouslyCoveredEdge)
{
    load(R"svg(<defs><view id="page" viewBox="0 0 192 96" inkscape:bleed="4"/></defs>
        <rect id="corner" x="-6" y="-8" width="16" height="16" fill="device-cmyk(0 0 0 1)"/>)svg");
    EXPECT_TRUE(inspect(*doc).findings.empty());
    Policy plan;
    plan.include_page_bleed = false;
    plan.custom_bleed_pt = {3, 6, 9, 0};
    auto const report = inspect(*doc, plan);
    EXPECT_TRUE(report.pages.at(0).bleed);
    EXPECT_TRUE(report.pages.at(0).bleed_included);
    ASSERT_EQ(report.findings.size(), 1u) << json(report);
    EXPECT_EQ(report.findings.front().rule, Rule::SolidCrossingUnbledEdge);
    EXPECT_EQ(report.findings.front().edge, TrimEdge::Left);
    plan.custom_bleed_pt = {};
    EXPECT_EQ(count(inspect(*doc, plan), Rule::SolidCrossingOmitted, "corner"), 1u);
    for (auto bad : {-1., 1441., std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        plan.custom_bleed_pt[3] = bad;
        EXPECT_THROW(inspect(*doc, plan), std::invalid_argument);
    }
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

TEST_F(PreflightReportTest, TypeAtMinimumSurvivesLayoutRounding)
{
    load(R"svg(<g font-family="sans-serif" fill="device-cmyk(0 0 0 1)">
      <text id="full" x="10" y="20" font-size="7pt">H</text>
      <text id="smaller" x="10" y="40" font-size="6.99pt">H</text>
      <text id="scaled" x="10" y="60" font-size="10pt">H</text>
      <text id="scaled-smaller" x="10" y="80" font-size="9.99pt">H</text>
    </g>)svg");
    auto check = [&](double scale, double limit, char const *exact, char const *small, double expected) {
        Policy policy;
        policy.output_scale = scale;
        policy.minimum_em_pt = limit;
        auto const report = inspect(*doc, policy);
        ASSERT_EQ(report.text_objects, 4u);
        EXPECT_EQ(count(report, Rule::SmallType, exact), 0u) << json(report);
        auto const row = std::ranges::find_if(report.findings, [&](Finding const &f) {
            return f.rule == Rule::SmallType && f.object == small;
        });
        ASSERT_TRUE(row != report.findings.end() && row->value) << json(report);
        EXPECT_NEAR(row->value->low, expected, 1e-6);
        EXPECT_DOUBLE_EQ(row->value->limit, limit);
    };
    check(1., 7., "full", "smaller", 6.99);
    check(.6, 6., "scaled", "scaled-smaller", 5.994);
}

TEST_F(PreflightReportTest, UnpaintedLinesAndHiddenThinSegments)
{
    load(R"svg(<defs><clipPath id="lower"><rect x="0" y="20" width="40" height="50"/></clipPath></defs>
      <path id="straight" d="M10 20H90 M12 40H64Z" stroke="device-cmyk(0 0 0 1)"/>
      <path id="axes" d="M10 20H35H90 M50 10V20V30Z M5 5L30 60" fill="red"/>
      <path id="curve" d="M10 40Q40 0 70 40" fill="red"/>
      <path id="both" d="M10 20H90 M30 30V60H60" fill="red"/>
      <path id="loop" d="M40 10L80 30H40L80 10Z" fill="blue"/>
      <path id="clipped" transform="scale(4 1)" d="M5 5H20V80" fill="none" stroke="black"
            stroke-width=".2" clip-path="url(#lower)"/>)svg");
    auto const report = inspect(*doc);
    EXPECT_EQ(count(report, Rule::RgbFill, "straight"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "axes"), 0u);
    EXPECT_EQ(count(report, Rule::RgbFill, "curve"), 1u);
    EXPECT_EQ(count(report, Rule::RgbFill, "both"), 1u);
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

TEST_F(PreflightReportTest, UnresolvedPaintServersAreNotNone)
{
    load(R"svg(<defs>
        <rect id="source" width="12" height="12" fill="context-stroke" stroke="none"/>
      </defs>
      <rect id="direct" x="10" y="10" width="12" height="12" fill="url(#absent)"/>
      <g fill="url(#absent)">
        <rect id="inherited" x="30" y="10" width="12" height="12"/>
        <rect id="override" x="50" y="10" width="12" height="12" fill="none"/>
      </g>
      <path id="line" d="M70 10h12" fill="none" stroke="url(#absent)" stroke-width=".01"/>
      <use id="copy" x="90" y="10" xlink:href="#source" stroke="url(#absent)"/>
      <rect id="fallback" x="110" y="10" width="12" height="12" fill="url(#absent) #123456"/>)svg");
    auto const report = inspect(*doc);
    for (auto id : {"direct", "inherited", "line", "copy", "fallback"}) {
        EXPECT_EQ(count(report, Rule::PaintUnknown, id), 1u) << id;
    }
    EXPECT_EQ(report.count(Severity::NotChecked), 5u);
    EXPECT_EQ(count(report, Rule::RgbFill, "fallback"), 1u);
    EXPECT_EQ(report.count(Severity::Warning), 1u);
    EXPECT_EQ(report.paints, 1u);
    EXPECT_EQ(report.spot_paints, 0u);
}

TEST_F(PreflightReportTest, SuppressedPaintDoesNotNeedAServer)
{
    load(R"svg(<rect x="10" y="10" width="12" height="12" fill="none" stroke="none"/>
      <g fill="url(#absent)" fill-opacity="0">
        <rect x="30" y="10" width="12" height="12"/>
      </g>
      <rect x="50" y="10" width="12" height="12" fill="url(#absent) rgba(255,0,0,0)"/>
      <path d="M70 10h12" fill="none" stroke="url(#absent)" stroke-width="0"/>
      <path d="M90 10h12" fill="none" stroke="url(#absent)" stroke-opacity="0"/>
      <rect x="110" y="10" width="12" height="12" opacity="0" fill="url(#absent)"/>)svg");
    auto const report = inspect(*doc);
    EXPECT_TRUE(report.findings.empty()) << json(report);
    EXPECT_EQ(report.paints, 0u);
}

TEST_F(PreflightReportTest, TextMarginUsesSignedFinalDistanceAndNamesTheEdge)
{
    Report report;
    auto &policy = report.policy;
    EXPECT_EQ(policy.text_margin_mm, 0);
    for (auto limit : {-1., 0.001, 100000.01, std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        policy.text_margin_mm = limit;
        EXPECT_FALSE(policy.valid());
    }
    for (auto limit : {0., 0.01, 100000., 3.5}) {
        policy.text_margin_mm = limit;
        EXPECT_TRUE(policy.valid());
    }
    auto &row = report.findings.emplace_back(Finding{Rule::TextNearTrim, Severity::Warning, "label", "label", 1});
    row.edge = TrimEdge::Right;
    row.value = Measurement{1.25, 1.25, policy.text_margin_mm};
    auto const inside = describe(row);
    EXPECT_NE(inside.find("1.25"), std::string::npos);
    EXPECT_NE(inside.find("3.5"), std::string::npos);
    row.value = Measurement{-.75, -.75, policy.text_margin_mm};
    auto const outside = describe(row);
    EXPECT_NE(outside.find("0.75"), std::string::npos);
    EXPECT_EQ(outside.find("-0.75"), std::string::npos);
    auto const result = json(report);
    for (auto part : {R"("text_margin_mm":3.5)", R"("text-near-trim")", R"("edge":"right")", R"("low":-0.75)"}) {
        EXPECT_NE(result.find(part), std::string::npos) << result;
    }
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

namespace Limits = Inkscape::UI::Dialog::PreflightLimits;

TEST_F(PreflightReportTest, NamedLimitsKeepOnlyTheFiveDisplayedLimits)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(Limits::ROOT);
    Policy p;
    p.output_scale = 5.0;
    p.include_page_bleed = false;
    p.custom_bleed_pt = {1, 2, 3, 4};
    p.minimum_ppi = 781;
    p.minimum_em_pt = 7.29;
    p.minimum_line_pt = 0.03;
    p.text_margin_mm = 4.07;
    p.maximum_cmyk_percent = 247;
    Limits::Preset saved;
    EXPECT_TRUE(Limits::list().empty());
    ASSERT_EQ(Limits::save_as("  Press | / A&B  ", p, saved), Limits::Result::Saved);
    auto choices = Limits::list();
    ASSERT_EQ(choices.size(), 1u);
    auto const &choice = choices.front();
    EXPECT_EQ(choice.name.raw(), "Press | / A&B");
    EXPECT_TRUE(Limits::current(choice));
    EXPECT_EQ(choice.limits.minimum_ppi, p.minimum_ppi);
    EXPECT_EQ(choice.limits.minimum_em_pt, p.minimum_em_pt);
    EXPECT_EQ(choice.limits.minimum_line_pt, p.minimum_line_pt);
    EXPECT_EQ(choice.limits.text_margin_mm, p.text_margin_mm);
    EXPECT_EQ(choice.limits.maximum_cmyk_percent, p.maximum_cmyk_percent);
    EXPECT_EQ(choice.limits.output_scale, 1.0);
    EXPECT_TRUE(choice.limits.include_page_bleed);
    EXPECT_EQ(choice.limits.custom_bleed_pt, Policy{}.custom_bleed_pt);
    p.text_margin_mm = p.maximum_cmyk_percent = 0;
    EXPECT_EQ(Limits::save_as("press   | / A&b", p, saved), Limits::Result::Duplicate);
    EXPECT_TRUE(Limits::current(choice));
    ASSERT_TRUE(Limits::erase(saved));
    ASSERT_EQ(Limits::save_as("Next", p, saved), Limits::Result::Saved);
    EXPECT_EQ(saved.slot, choice.slot);
    EXPECT_FALSE(Limits::current(choice));
    EXPECT_FALSE(Limits::erase(choice));
    ASSERT_TRUE(Limits::current(saved));
    EXPECT_EQ(saved.limits.text_margin_mm, 0);
    EXPECT_EQ(saved.limits.maximum_cmyk_percent, 0);
}

TEST_F(PreflightReportTest, NamedLimitsPreserveUnreadableSetsAndRejectAmbiguity)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(Limits::ROOT);
    auto key = [](unsigned i) { return std::string(Limits::ROOT) + "/set" + std::to_string(i); };
    std::array records = {"2|300|600|25|0|0|New", "1|150|600|25|0|401|Bad", "1|100|600|25|100|0",
                          "1|300|600|25|0|0|   ", "1|300|6.1|25|0|0|Old", "1|-2|600|25|0|0|A"};
    for (unsigned i = 0; i < records.size(); ++i) prefs->setString(key(i), records[i]);
    ASSERT_TRUE(Limits::list().empty());
    Limits::Preset saved;
    for (auto const &bad : {"  ", "\u200b", "Bad\nname", "Bad\uffff"}) {
        EXPECT_EQ(Limits::save_as(bad, {}, saved), Limits::Result::InvalidName);
    }
    EXPECT_EQ(Limits::save_as(std::string(61, 'x'), {}, saved), Limits::Result::InvalidName);
    for (double value : {-1., 0., .001, 1.003, 100000.01, std::numeric_limits<double>::quiet_NaN()}) {
        Policy bad;
        bad.minimum_line_pt = value;
        EXPECT_EQ(Limits::save_as("Invalid", bad, saved), Limits::Result::InvalidLimits);
    }
    Policy extra;
    extra.text_margin_mm = 1e-12;
    EXPECT_EQ(Limits::save_as("No silent rounding to zero", extra, saved), Limits::Result::InvalidLimits);
    extra.text_margin_mm = 100000.;
    extra.maximum_cmyk_percent = 250.01;
    EXPECT_EQ(Limits::save_as("Not a whole percent", extra, saved), Limits::Result::InvalidLimits);
    extra.maximum_cmyk_percent = 400;
    ASSERT_EQ(Limits::save_as(std::string(60, 'Z'), extra, saved), Limits::Result::Saved);
    EXPECT_TRUE(Limits::erase(saved));
    ASSERT_EQ(Limits::save_as("Caf\u00e9", {}, saved), Limits::Result::Saved);
    EXPECT_EQ(saved.slot, records.size());
    EXPECT_EQ(Limits::save_as("CAFE\u0301", {}, saved), Limits::Result::Duplicate);
    for (unsigned i = saved.slot + 1; i < Limits::MAX_SETS; ++i) prefs->setString(key(i), "unknown");
    EXPECT_EQ(Limits::save_as("Overflow", {}, saved), Limits::Result::Full);
    EXPECT_EQ(Limits::list().size(), 1u);
    for (unsigned i = 0; i < records.size(); ++i) EXPECT_EQ(prefs->getString(key(i)).raw(), records[i]);
}
} // namespace
