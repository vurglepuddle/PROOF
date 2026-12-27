// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <string>
#include <vector>

#include "colors/cms/profile.h"
#include "colors/document-cms.h"
#include "doc-per-case-test.h"
#include "document.h"
#include "object/sp-object.h"
#include "preflight/paint.h"
#include "xml/repr.h"

namespace {
using namespace Inkscape;
using namespace Inkscape::Preflight;

struct PreflightPaintTest : DocPerCaseTest {
    std::unique_ptr<SPDocument> doc;

    void load(std::string const &body)
    {
        doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' "
            "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='100' height='100'>" + body + "</svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
    }

    PaintInspection get(PaintInspector &inspect, char const *id, bool stroke = false, SPStyle const *context = nullptr)
    {
        auto node = doc->getObjectById(id);
        if (!node || !node->style) {
            ADD_FAILURE() << "No style for " << id;
            return {};
        }
        return inspect.inspect(*node, *node->style, stroke, context);
    }
};

TEST_F(PreflightPaintTest, FlatPaintAndInheritedText)
{
    load(R"svg(<text fill="#000000"><tspan id="span">Word</tspan></text>
      <path id="line" fill="none" stroke="#808080"/>
      <rect id="paper" fill="device-cmyk(0 0 0 0)" stroke="#ffffff"/>
      <path id="k" fill="device-cmyk(0 0 0 1)" stroke="lab(55 14 32)"/>
      <path id="context" fill="context-stroke" stroke="context-fill"/>)svg");
    PaintInspector inspect(*doc);
    EXPECT_TRUE(get(inspect, "span").has_rgb);
    EXPECT_FALSE(get(inspect, "span").white);
    EXPECT_EQ(get(inspect, "line").model, PaintModel::None);
    EXPECT_TRUE(get(inspect, "line", true).has_rgb);
    EXPECT_TRUE(get(inspect, "paper").white);
    EXPECT_TRUE(get(inspect, "paper", true).white);
    EXPECT_FALSE(get(inspect, "k").white);
    EXPECT_EQ(get(inspect, "k", true).model, PaintModel::Lab);
    EXPECT_TRUE(get(inspect, "context").incomplete);
    auto context = doc->getObjectById("k")->style;
    EXPECT_EQ(get(inspect, "context", false, context).model, PaintModel::Lab);
    EXPECT_EQ(get(inspect, "context", true, context).model, PaintModel::CMYK);
}

TEST_F(PreflightPaintTest, SourceCmykPercentUsesTheOriginalRecipe)
{
    load(R"svg(<defs>
      <linearGradient id="solid" inkscape:swatch="solid">
        <stop stop-color="device-cmyk(.6 .7 .8 .9)" stop-opacity=".25"/></linearGradient>
      <linearGradient id="clear" inkscape:swatch="solid">
        <stop stop-color="device-cmyk(1 1 1 1)" stop-opacity="0"/></linearGradient>
      </defs>
      <g fill="device-cmyk(.765432 .5 1 1)"><path id="p" fill-opacity=".5" stroke="device-cmyk(1 1 1 1)"/></g>
      <rect id="swatch" fill="url(#solid)" stroke="url(#clear)"/>
      <rect id="quiet" fill="device-cmyk(1 1 1 1)" fill-opacity="0" stroke="none"/>
      <rect id="source" fill="url(#solid)" fill-opacity="0" stroke="url(#clear)" stroke-opacity="0"/>
      <rect id="missing" fill="url(#absent) device-cmyk(1 1 1 1)"/>
      <path id="context" fill="context-fill" stroke="context-stroke"/>)svg");
    PaintInspector inspect(*doc);
    EXPECT_NEAR(get(inspect, "p").max_process_cmyk_percent, 326.5432, 1e-10);
    EXPECT_EQ(get(inspect, "p", true).max_process_cmyk_percent, 400);
    EXPECT_NEAR(get(inspect, "swatch").max_process_cmyk_percent, 300, 1e-10);
    EXPECT_EQ(get(inspect, "swatch", true).max_process_cmyk_percent, 0);
    EXPECT_EQ(get(inspect, "quiet").max_process_cmyk_percent, 0);
    EXPECT_EQ(get(inspect, "quiet", true).max_process_cmyk_percent, 0);
    EXPECT_EQ(get(inspect, "missing").max_process_cmyk_percent, 0);
    auto const context = get(inspect, "context", false, doc->getObjectById("quiet")->style);
    EXPECT_EQ(context.max_process_cmyk_percent, 400);
    auto const source = doc->getObjectById("source")->style;
    EXPECT_NEAR(get(inspect, "context", false, source).max_process_cmyk_percent, 300, 1e-10);
    EXPECT_EQ(get(inspect, "context", true, source).max_process_cmyk_percent, 0);
}

TEST_F(PreflightPaintTest, SourceCmykPercentUsesOnlyRelevantStops)
{
    load(R"svg(<defs>
      <linearGradient id="mixed">
        <stop proof:ink="Foil" proof:ink-alternate="device-cmyk(1 1 1 1)" stop-color="device-cmyk(1 1 1 1)"/>
        <stop offset=".3" stop-color="device-cmyk(.75 .75 .75 1)" stop-opacity="0"/>
        <stop offset=".6" stop-color="red"/>
        <stop offset="1" stop-color="device-cmyk(0 0 0 1)"/>
      </linearGradient>
      <radialGradient id="point" xlink:href="#mixed" r="0"/>
      <linearGradient id="partial"><stop proof:ink="Missing"/>
        <stop offset="1" stop-color="device-cmyk(.5 .5 .5 1)"/></linearGradient>
      <linearGradient id="clear"><stop stop-color="device-cmyk(1 1 1 1)" stop-opacity="0"/>
        <stop offset="1" stop-color="red" stop-opacity="0"/></linearGradient>
      <linearGradient id="unknown"><stop stop-color="device-cmyk(1 1 1 1)" stop-opacity="0"/>
        <stop offset="1" proof:ink="Missing" stop-opacity="0"/></linearGradient>
      </defs>
      <rect id="ramp" fill="url(#mixed)" stroke="url(#point)"/>
      <rect id="other" fill="url(#partial)" stroke="url(#clear)"/>
      <rect id="silent" fill="url(#unknown)"/>)svg");
    PaintInspector inspect(*doc);
    auto const mixed = get(inspect, "ramp");
    EXPECT_TRUE(mixed.has_spot && mixed.has_rgb);
    EXPECT_EQ(mixed.max_process_cmyk_percent, 325);
    EXPECT_EQ(get(inspect, "ramp", true).max_process_cmyk_percent, 100);
    auto const partial = get(inspect, "other");
    EXPECT_TRUE(partial.incomplete);
    EXPECT_EQ(partial.max_process_cmyk_percent, 250);
    EXPECT_EQ(get(inspect, "other", true).max_process_cmyk_percent, 0);
    auto const silent = get(inspect, "silent");
    EXPECT_TRUE(silent.incomplete);
    EXPECT_EQ(silent.max_process_cmyk_percent, 0);
}

TEST_F(PreflightPaintTest, SourceCmykPeakSkipsUnreachableAndTransparentIntervals)
{
    load(R"svg(<defs>
      <linearGradient id="jump">
        <stop stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
        <stop offset=".5" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
        <stop offset=".3" stop-color="device-cmyk(1 1 1 1)"/>
        <stop offset=".5" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
        <stop offset="1" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
      </linearGradient>
      <linearGradient id="repeat" xlink:href="#jump" spreadMethod="repeat"/>
      <radialGradient id="reflect" xlink:href="#repeat" spreadMethod="reflect"/>
      <linearGradient id="clear">
        <stop stop-color="#123456"/>
        <stop offset=".2" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
        <stop offset=".5" stop-color="device-cmyk(1 1 1 1)" stop-opacity="0"/>
        <stop offset=".8" stop-color="device-cmyk(0 0 1 0)" stop-opacity="0"/>
        <stop offset="1" proof:ink="Foil" proof:ink-alternate="#ff0000" stop-color="#ff0000"/>
      </linearGradient>
      </defs>
      <rect id="a" fill="url(#repeat)" stroke="url(#reflect)"/>
      <rect id="b" fill="url(#clear)"/>)svg");
    PaintInspector inspect(*doc, true);
    // The only opaque stop lies inside a triple jump after SVG normalization.
    EXPECT_EQ(get(inspect, "a").max_process_cmyk_percent, 0);
    EXPECT_EQ(get(inspect, "a", true).max_process_cmyk_percent, 0);
    auto const mixed = get(inspect, "b");
    EXPECT_TRUE(mixed.has_spot && mixed.has_rgb);
    EXPECT_FALSE(mixed.incomplete);
    EXPECT_EQ(mixed.max_process_cmyk_percent, 100);
}

TEST_F(PreflightPaintTest, SourceCmykPeakKeepsBothFadesAndPadColours)
{
    load(R"svg(<defs>
      <linearGradient id="left">
        <stop stop-color="#000000"/>
        <stop offset=".5" stop-color="device-cmyk(1 1 .5 1)" stop-opacity="0"/>
        <stop offset=".5" stop-color="device-cmyk(1 1 1 1)"/>
        <stop offset=".5" stop-color="#ffffff"/>
        <stop offset="1" stop-color="#000000"/>
      </linearGradient>
      <linearGradient id="right">
        <stop offset=".5" stop-color="#ffffff"/>
        <stop offset=".5" stop-color="device-cmyk(1 .25 1 1)" stop-opacity="0"/>
        <stop offset=".50000012" stop-color="#123456"/>
        <stop offset="1" proof:ink="Missing"/>
      </linearGradient>
      <linearGradient id="ends">
        <stop offset="0" stop-color="device-cmyk(1 1 .75 1)"/>
        <stop offset="0" stop-color="device-cmyk(0 0 0 1)"/>
        <stop offset="1" stop-color="device-cmyk(0 0 1 0)"/>
        <stop offset="1" stop-color="device-cmyk(1 1 .25 1)"/>
      </linearGradient>
      <radialGradient id="point" xlink:href="#ends" r="0"/>
      </defs>
      <rect id="a" fill="url(#left)" stroke="url(#right)"/>
      <rect id="b" fill="url(#ends)" stroke="url(#point)"/>)svg");
    PaintInspector inspect(*doc, true);
    EXPECT_EQ(get(inspect, "a").max_process_cmyk_percent, 350);
    auto const narrow = get(inspect, "a", true);
    EXPECT_TRUE(narrow.incomplete);
    EXPECT_EQ(narrow.max_process_cmyk_percent, 325);
    EXPECT_EQ(get(inspect, "b").max_process_cmyk_percent, 375);
    EXPECT_EQ(get(inspect, "b", true).max_process_cmyk_percent, 325);
}

TEST_F(PreflightPaintTest, SourceCmykMeshKeepsKnownRecipesWithoutCountingInkPreviews)
{
    load(R"svg(<defs>
      <meshgradient id="mixed"><meshrow><meshpatch>
        <stop path="l 1,0" proof:ink="Foil" proof:ink-alternate="device-cmyk(1 1 1 1)"
              stop-color="device-cmyk(1 1 1 1)"/>
        <stop path="l 0,1" proof:ink="All" stop-color="device-cmyk(1 1 1 1)"/>
        <stop path="l -1,0" stop-color="#000000 icc-color(Missing, 1, 1, 1, 1)"/>
        <stop path="l" stop-color="device-cmyk(.75 .75 .75 1)"/>
      </meshpatch></meshrow></meshgradient>
      <meshgradient id="clear"><meshrow><meshpatch>
        <stop path="l 1,0" stop-color="device-cmyk(1 1 1 1)" stop-opacity="0"/>
        <stop path="l 0,1" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
        <stop path="l -1,0" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
        <stop path="l" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>
      </meshpatch></meshrow></meshgradient>
      <meshgradient id="partial"><meshrow><meshpatch>
        <stop path="l 1,0" stop-color="device-cmyk(1 1 1 1)"/>
      </meshpatch></meshrow></meshgradient>
      </defs><rect id="paints" fill="url(#mixed)" stroke="url(#clear)"/>
      <rect id="broken" fill="url(#partial)"/>)svg");
    PaintInspector inspect(*doc, true);
    auto const mixed = get(inspect, "paints");
    EXPECT_TRUE(mixed.incomplete);
    EXPECT_EQ(mixed.model, PaintModel::Unknown);
    EXPECT_EQ(mixed.max_process_cmyk_percent, 325);
    EXPECT_TRUE(mixed.spot_inks.empty());
    auto const clear = get(inspect, "paints", true);
    EXPECT_EQ(clear.model, PaintModel::None);
    EXPECT_EQ(clear.max_process_cmyk_percent, 0);
    auto const broken = get(inspect, "broken");
    EXPECT_TRUE(broken.incomplete);
    EXPECT_EQ(broken.max_process_cmyk_percent, 0);
}

TEST_F(PreflightPaintTest, SourceCmykMeshUsesTheTaggedCornerNumbers)
{
    load(R"svg(<defs><meshgradient id="grid"><meshrow><meshpatch>
        <stop id="tagged" path="l 1,0"/>
        <stop path="l 0,1" stop-color="device-cmyk(0 0 0 1)"/>
        <stop path="l -1,0" stop-color="device-cmyk(0 0 0 1)"/>
        <stop path="l" stop-color="device-cmyk(0 0 0 1)"/>
      </meshpatch></meshrow></meshgradient></defs>
      <rect id="paint" fill="url(#grid)"/>)svg");
    auto press = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(press);
    doc->getDocumentCMS().addProfile(press, "Press", Colors::RenderingIntent::RELATIVE_COLORIMETRIC);
    doc->getObjectById("tagged")->setAttribute("stop-color", "#fff icc-color(Press, 1, .75, 1, 1)");
    doc->ensureUpToDate();
    PaintInspector inspect(*doc, true);
    auto const tagged = get(inspect, "paint");
    EXPECT_FALSE(tagged.incomplete);
    EXPECT_EQ(tagged.model, PaintModel::CMYK);
    EXPECT_NEAR(tagged.max_process_cmyk_percent, 375, 1e-8);
}

TEST_F(PreflightPaintTest, SpotAlternateAndFallbackAreNotProcessPaint)
{
    load(R"svg(<defs>
      <linearGradient id="s" inkscape:swatch="solid" proof:ink="S" proof:ink-alternate="#ff0000" proof:ink-tint="0">
        <stop stop-color="white"/></linearGradient>
      <linearGradient id="k" inkscape:swatch="solid" proof:ink="Black" proof:ink-alternate="device-cmyk(0 0 0 1)">
        <stop stop-color="black"/></linearGradient>
      </defs><rect id="paint" fill="url(#s) #00ff00" stroke="url(#k)"/>
      <rect id="bad" fill="url(#missing) #00ff00" stroke="#ff0000 icc-color(Missing, 0.1, 0.2, 0.3)"/>)svg");
    PaintInspector inspect(*doc);
    auto spot = get(inspect, "paint");
    EXPECT_EQ(spot.model, PaintModel::Spot);
    EXPECT_TRUE(spot.has_spot);
    EXPECT_FALSE(spot.has_rgb);
    EXPECT_FALSE(spot.white);
    EXPECT_EQ(get(inspect, "paint", true).model, PaintModel::CMYK);
    EXPECT_TRUE(get(inspect, "bad").incomplete);
    EXPECT_TRUE(get(inspect, "bad").has_rgb);
    EXPECT_TRUE(get(inspect, "bad", true).incomplete);
    EXPECT_FALSE(get(inspect, "bad", true).has_rgb);
}

TEST_F(PreflightPaintTest, SpotInventoryUsesResolvedSolidAndContextAtZeroTint)
{
    load(R"svg(<defs>
      <linearGradient id="solid" inkscape:swatch="solid" proof:ink="Fine Blue" proof:ink-tint="0"
        proof:ink-alternate="#0033cc"><stop stop-color="white"/></linearGradient>
      <linearGradient id="process" inkscape:swatch="solid" proof:ink="Black"
        proof:ink-alternate="device-cmyk(0 0 0 1)"><stop stop-color="black"/></linearGradient>
      <linearGradient id="all" inkscape:swatch="solid" proof:ink="All"
        proof:ink-alternate="device-cmyk(1 1 1 1)"><stop stop-color="black"/></linearGradient>
      </defs>
      <rect id="direct" fill="url(#solid)" stroke="url(#process)"/>
      <rect id="inactive" fill="url(#solid)" fill-opacity="0"/>
      <path id="context" fill="context-fill" stroke="url(#all)"/>)svg");
    PaintInspector inspect(*doc);
    auto const id = inspect.inks().find("Fine Blue");
    ASSERT_TRUE(id);
    EXPECT_GE(*id, Ink::FirstSpot);
    auto const direct = get(inspect, "direct");
    EXPECT_EQ(direct.spot_inks, std::vector<Ink::InkId>{*id});
    EXPECT_FALSE(direct.spot_inks_truncated);
    EXPECT_TRUE(get(inspect, "inactive").spot_inks.empty());
    auto const context = get(inspect, "context", false, doc->getObjectById("inactive")->style);
    EXPECT_EQ(context.spot_inks, direct.spot_inks);
    EXPECT_TRUE(get(inspect, "direct", true).spot_inks.empty());
    EXPECT_TRUE(get(inspect, "context", true).spot_inks.empty());
    EXPECT_EQ(get(inspect, "direct", true).max_process_cmyk_percent, 0); // Named Black
    EXPECT_EQ(get(inspect, "context", true).max_process_cmyk_percent, 0); // Registration
    EXPECT_TRUE(get(inspect, "context").spot_inks.empty());
}

TEST_F(PreflightPaintTest, SpotInventoryKeepsPartialEvidenceAndSeparatesCollapsedRamps)
{
    load(R"svg(<defs>
      <linearGradient id="stops">
        <stop proof:ink="lake" proof:ink-alternate="red" stop-color="red" stop-opacity="0"/>
        <stop offset=".2" proof:ink="Lake" proof:ink-alternate="blue" stop-color="blue"/>
        <stop offset=".4" proof:ink="Missing"/>
        <stop offset=".6" proof:ink="Retired" proof:ink-alternate="red" stop-color="blue"/>
        <stop offset="1" proof:ink="Lake" proof:ink-alternate="blue" stop-color="blue"/>
      </linearGradient>
      <radialGradient id="point" r="0" xlink:href="#stops"/>
      <linearGradient id="copy" xlink:href="#stops"/>
      <linearGradient id="silent">
        <stop proof:ink="Lake" proof:ink-alternate="blue" stop-color="blue" stop-opacity="0"/>
        <stop offset="1" stop-color="red" stop-opacity="0"/>
      </linearGradient>
      </defs>
      <rect id="ramp" fill="url(#stops)" stroke="url(#point)"/>
      <rect id="alias" fill="url(#copy)" stroke="url(#silent)"/>)svg");
    PaintInspector inspect(*doc);
    auto const lower = inspect.inks().find("lake"), upper = inspect.inks().find("Lake");
    ASSERT_TRUE(lower && upper);
    auto const point = get(inspect, "ramp", true);
    EXPECT_EQ(point.spot_inks, std::vector<Ink::InkId>{*upper});
    EXPECT_FALSE(point.incomplete);
    auto const ramp = get(inspect, "ramp");
    EXPECT_TRUE(ramp.incomplete && ramp.has_spot);
    EXPECT_EQ(ramp.spot_inks, (std::vector<Ink::InkId>{*upper, *lower}));
    EXPECT_EQ(get(inspect, "alias").spot_inks, ramp.spot_inks);
    EXPECT_EQ(get(inspect, "ramp", true).spot_inks, point.spot_inks);
    for (int i = 0; i < 2; ++i) {
        auto const silent = get(inspect, "alias", true);
        EXPECT_FALSE(silent.has_spot || silent.spot_inks_truncated);
        EXPECT_TRUE(silent.spot_inks.empty());
    }
}

TEST_F(PreflightPaintTest, SpotInventoryLimitsDistinctNamesAndRetainsSortedPrefix)
{
    auto ramp = [](std::string const &id, int count) {
        std::string svg = "<linearGradient id='" + id + "'>";
        for (int i = count; i >= 0; --i) {
            // Descending names, with the final name duplicated on purpose.
            svg += "<stop offset='" + std::to_string(double(count - i) / count) + "' proof:ink='Ink" +
                   std::to_string(i ? 999 + i : 1000) + "' proof:ink-alternate='#ff0000' stop-color='#ff0000'/>";
        }
        return svg + "</linearGradient>";
    };
    load("<defs>" + ramp("exact", 256) + ramp("extra", 257) +
         "<radialGradient id='alias' xlink:href='#extra'/></defs>"
         "<rect id='r' fill='url(#exact)' stroke='url(#extra)'/><rect id='copy' fill='url(#alias)'/>");
    PaintInspector inspect(*doc);
    auto const exact = get(inspect, "r");
    ASSERT_EQ(exact.spot_inks.size(), 256u);
    EXPECT_FALSE(exact.spot_inks_truncated || exact.incomplete);
    for (unsigned i = 0; i < 256; ++i) EXPECT_EQ(exact.spot_inks[i], Ink::FirstSpot + i);
    for (auto const &more : {get(inspect, "r", true), get(inspect, "copy")}) {
        EXPECT_TRUE(more.has_spot && more.spot_inks_truncated);
        EXPECT_FALSE(more.incomplete);
        EXPECT_EQ(more.spot_inks, exact.spot_inks);
    }
}

TEST_F(PreflightPaintTest, StopsBeforeInterpolation)
{
    load(R"svg(<defs>
      <linearGradient id="ink"><stop proof:ink="S" proof:ink-alternate="#ff0000" stop-color="#ff0000"/>
        <stop offset="1" stop-color="device-cmyk(0 1 0 0)"/></linearGradient>
      <linearGradient id="rgb"><stop proof:ink="S" proof:ink-alternate="#ff0000" stop-color="#ff0000"/>
        <stop offset="1" stop-color="#3366cc"/></linearGradient>
      <radialGradient id="ref" xlink:href="#rgb"/>
      <linearGradient id="process"><stop stop-color="device-cmyk(0 0 0 0)"/>
        <stop offset="1" stop-color="#ffffff"/></linearGradient>
      <linearGradient id="broken"><stop proof:ink="Missing"/><stop offset="1" stop-color="#3366cc"/></linearGradient>
      </defs><path id="p" fill="url(#ink)" stroke="url(#ref)"/>
      <rect id="q" fill="url(#process)" stroke="url(#broken)"/>)svg");
    PaintInspector inspect(*doc);
    auto cmyk = get(inspect, "p");
    EXPECT_EQ(cmyk.model, PaintModel::Mixed);
    EXPECT_TRUE(cmyk.has_spot);
    EXPECT_FALSE(cmyk.has_rgb);
    auto rgb = get(inspect, "p", true);
    EXPECT_EQ(rgb.model, PaintModel::Mixed);
    EXPECT_TRUE(rgb.has_spot && rgb.has_rgb);
    EXPECT_FALSE(rgb.incomplete);
    auto process = get(inspect, "q");
    EXPECT_TRUE(process.has_rgb);
    EXPECT_FALSE(process.has_spot || process.white);
    EXPECT_EQ(process.model, PaintModel::Mixed);
    auto broken = get(inspect, "q", true);
    EXPECT_TRUE(broken.incomplete);
    EXPECT_TRUE(broken.has_rgb);
    EXPECT_EQ(broken.model, PaintModel::Unknown);
}

TEST_F(PreflightPaintTest, InvisibleRampsAndTransparentEndpoints)
{
    load(R"svg(<defs>
      <linearGradient id="gone"><stop stop-color="#ff0000" stop-opacity="0"/>
        <stop offset="1" stop-color="#0000ff" stop-opacity="0"/></linearGradient>
      <linearGradient id="fade"><stop stop-color="#ff0000" stop-opacity="0"/>
        <stop offset="1" stop-color="device-cmyk(0 0 0 1)"/></linearGradient>
      </defs><path id="p" fill="url(#gone)" stroke="url(#fade)"/>
      <rect id="q" fill="rgba(255, 255, 255, 0)" stroke="#123456" stroke-opacity="0"/>
      <path id="r" fill="context-stroke"/>)svg");
    PaintInspector inspect(*doc);
    EXPECT_EQ(get(inspect, "p").model, PaintModel::None);
    EXPECT_FALSE(get(inspect, "p").has_rgb);
    EXPECT_TRUE(get(inspect, "p", true).has_rgb);
    EXPECT_EQ(get(inspect, "q").model, PaintModel::None);
    EXPECT_FALSE(get(inspect, "q").white);
    EXPECT_TRUE(get(inspect, "r", false, doc->getObjectById("q")->style).has_rgb);
}

TEST_F(PreflightPaintTest, ZeroLengthGradientsUseOnlyTheLastStop)
{
    load(R"svg(<defs>
      <linearGradient id="stops">
        <stop stop-color="#123456"/>
        <stop offset=".4" proof:ink="S" proof:ink-alternate="#ff0000" stop-color="#ff0000"/>
        <stop offset=".8" stop-color="device-cmyk(0 0 0 1)"/>
        <title>After the last stop</title>
      </linearGradient>
      <linearGradient id="point" xlink:href="#stops" x1=".25" y1=".5" x2=".25" y2=".5" spreadMethod="repeat"/>
      <linearGradient id="short" xlink:href="#stops" x1=".25" y1=".5" x2=".25" y2=".5001"/>
      <radialGradient id="gone" r="0" spreadMethod="reflect">
        <stop proof:ink="S" proof:ink-alternate="#ff0000" stop-color="#ff0000"/>
        <stop offset="1" stop-color="#123456" stop-opacity="0"/>
      </radialGradient>
      <radialGradient id="small" xlink:href="#gone" r=".0001"/>
      <radialGradient id="spot" r="0">
        <stop stop-color="#123456"/>
        <stop offset="1" proof:ink="S" proof:ink-alternate="#ff0000" stop-color="#ff0000"/>
      </radialGradient>
      </defs>
      <rect id="flat" fill="url(#point)" stroke="url(#gone)"/>
      <rect id="near" fill="url(#short)" stroke="url(#small)"/>
      <rect id="ink" fill="url(#spot)"/>)svg");
    PaintInspector inspect(*doc);
    auto const flat = get(inspect, "flat");
    EXPECT_EQ(flat.model, PaintModel::CMYK);
    EXPECT_FALSE(flat.incomplete || flat.has_rgb || flat.has_spot);
    auto const gone = get(inspect, "flat", true);
    EXPECT_EQ(gone.model, PaintModel::None);
    EXPECT_FALSE(gone.incomplete || gone.has_rgb || gone.has_spot);
    auto const ink = get(inspect, "ink");
    EXPECT_EQ(ink.model, PaintModel::Spot);
    EXPECT_TRUE(ink.has_spot);
    EXPECT_FALSE(ink.incomplete || ink.has_rgb);
    for (bool stroke : {false, true}) {
        auto const ramp = get(inspect, "near", stroke);
        EXPECT_TRUE(ramp.has_spot && ramp.has_rgb);
        EXPECT_FALSE(ramp.incomplete);
    }
}

TEST_F(PreflightPaintTest, AssignedPressKeepsSourceModel)
{
    load("<g id='parent'><rect id='child'/></g>");
    auto press = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(press);
    doc->getDocumentCMS().addProfile(press, "Press", Colors::RenderingIntent::RELATIVE_COLORIMETRIC);
    doc->getObjectById("parent")->setAttribute("fill", "#123456 icc-color(Press, 0.25, 0.5, 0.75, 1)");
    doc->ensureUpToDate();
    {
        PaintInspector tagged(*doc);
        EXPECT_EQ(get(tagged, "child").max_process_cmyk_percent, 250);
    }
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    doc->getReprRoot()->setAttribute("proof:color-profile", "Press");
    doc->getObjectById("parent")->setAttribute("style", "fill:#123456;stroke:#000000 icc-color(Press, 0, 0, 0, 1)");
    doc->ensureUpToDate();
    PaintInspector inspect(*doc);
    EXPECT_TRUE(get(inspect, "child").has_rgb);
    EXPECT_EQ(get(inspect, "child").max_process_cmyk_percent, 0);
    EXPECT_EQ(get(inspect, "child", true).model, PaintModel::CMYK);
    EXPECT_EQ(get(inspect, "child", true).max_process_cmyk_percent, 100);
    EXPECT_FALSE(get(inspect, "child", true).has_rgb);
}

} // namespace
