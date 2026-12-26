// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>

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
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    doc->getReprRoot()->setAttribute("proof:color-profile", "Press");
    doc->getObjectById("parent")->setAttribute("style", "fill:#123456;stroke:#000000 icc-color(Press, 0, 0, 0, 1)");
    doc->ensureUpToDate();
    PaintInspector inspect(*doc);
    EXPECT_TRUE(get(inspect, "child").has_rgb);
    EXPECT_EQ(get(inspect, "child", true).model, PaintModel::CMYK);
    EXPECT_FALSE(get(inspect, "child", true).has_rgb);
}

} // namespace
