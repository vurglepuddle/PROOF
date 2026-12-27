// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>

#include "document.h"
#include "extension/internal/pdfoutput/export-outlines.h"
#include "inkscape.h"
#include "object/sp-clippath.h"
#include "object/sp-item.h"
#include "object/sp-rect.h"
#include "object/sp-shape.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "preferences.h"
#include "selection.h"
#include "style.h"
#include "xml/repr.h"

namespace {
using namespace Inkscape;
using namespace Extension::Internal::PdfBuilder;

unsigned strokes(SPObject *object)
{
    unsigned count = is<SPShape>(object) && object->style && !object->style->stroke.isNone();
    for (auto &child : object->children) count += strokes(&child);
    return count;
}

class PdfOutlineTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!Application::exists()) Application::create(false);
    }

    std::unique_ptr<SPDocument> document(std::string const &body)
    {
        return SPDocument::createNewDocFromMem("<svg xmlns='http://www.w3.org/2000/svg' "
            "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' xmlns:proof='urn:x-proof:document:1' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='200' height='200'>" + body + "</svg>");
    }
};

TEST_F(PdfOutlineTest, TransparentLettersStillClipWhenOutlined)
{
    auto doc = document(R"svg(
      <defs><clipPath id="cutout"><text x="20" y="40" font-size="30"><tspan visibility="hidden">H</tspan><tspan
        x="90" opacity="0">H</tspan></text></clipPath></defs>
      <rect width="200" height="200" clip-path="url(#cutout)"/>
      <text x="10" y="20"><tspan visibility="hidden">Hidden</tspan></text>
      <text x="10" y="60"><tspan opacity="0">Transparent</tspan></text>
      )svg");
    ASSERT_TRUE(doc);
    Extension::ExportReport report;
    outline_for_export(doc.get(), true, false, &report);
    EXPECT_FALSE(report.has_errors());
    auto clip = cast<SPClipPath>(doc->getObjectById("cutout"));
    ASSERT_TRUE(clip);
    auto const parts = clip->getParts({}, Geom::identity());
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_FALSE(parts.front().text);
    auto box = parts.front().path.boundsFast();
    ASSERT_TRUE(box);
    EXPECT_GT(box->left(), 80);
    EXPECT_LT(box->right(), 140);
}

TEST_F(PdfOutlineTest, SpanOpacityWarnsOnlyForPaintedBlanks)
{
    auto doc = document(R"svg(<g font-family="sans-serif" font-size="16" xml:space="preserve">
      <text id="plain" x="10" y="24" style="mix-blend-mode:multiply">A<tspan opacity=".5"><tspan
        fill="red">    </tspan></tspan>B</text>
      <text id="line" x="10" y="56" style="mix-blend-mode:multiply">A<tspan opacity=".5"><tspan
        fill="none" style="text-decoration-line:underline;text-decoration-fill:red">    </tspan></tspan>B</text>
      <text id="simple" x="10" y="88">A<tspan opacity=".5" text-decoration="underline">    </tspan>B</text>
    </g>)svg");
    ASSERT_TRUE(doc);
    Extension::ExportReport report;
    outline_for_export(doc.get(), true, false, &report);
    ASSERT_FALSE(report.has_errors()) << report.details(true);
    ASSERT_EQ(report.findings.size(), 1u) << report.details(true);
    EXPECT_EQ(report.findings.front().object, "line");
    EXPECT_EQ(report.findings.front().severity, Extension::Severity::Warning);
}

TEST_F(PdfOutlineTest, SpanOpacityNamesOnlyPaintedOutlineCopies)
{
    auto doc = document(R"svg(<defs>
      <g><g><text id="template" x="8" y="24">A<tspan opacity=".5"
        style="mix-blend-mode:multiply"><tspan>B</tspan></tspan></text></g></g>
      <g><text id="unused" style="mix-blend-mode:multiply">C<tspan opacity=".5">D</tspan></text></g>
    </defs>
    <use id="placed" xlink:href="#template" y="12"/>
    <g opacity="0"><use id="transparent" xlink:href="#template" y="36"/></g>
    <g display="none"><text id="hidden" x="8" y="84"
      style="mix-blend-mode:multiply">E<tspan opacity=".5">F</tspan></text></g>
    <g visibility="hidden"><text id="override" x="8" y="108" style="mix-blend-mode:multiply"><tspan
      visibility="visible" opacity=".5">G</tspan></text></g>
    <g opacity="0"><defs><mask id="mask"><text id="mask-letters" x="8" y="140"
      fill="white"><tspan opacity=".5">H</tspan></text></mask></defs></g>
    <rect width="200" height="200" mask="url(#mask)"/>)svg");
    ASSERT_TRUE(doc);
    Extension::ExportReport report;
    outline_for_export(doc.get(), true, false, &report);
    ASSERT_FALSE(report.has_errors()) << report.details(true);
    ASSERT_EQ(report.findings.size(), 3u) << report.details(true);
    for (auto id : {"placed", "override", "mask-letters"}) {
        EXPECT_TRUE(std::ranges::any_of(report.findings, [&](auto const &finding) {
            return finding.object == id && finding.severity == Extension::Severity::Warning;
        })) << report.details(true);
    }
}

TEST_F(PdfOutlineTest, UnlinkAndOutlineRespectDisplayOnClones)
{
    for (bool pdf : {false, true}) {
        SCOPED_TRACE(pdf ? "PDF outlines" : "Unlink Clone");
        auto doc = document(R"svg(<defs>
          <text id="letters" x="4" y="20">H</text>
          <text id="explicit" x="4" y="20" style="display:inline;visibility:visible">H</text>
          <rect id="unused" width="12" height="10" display="none"/>
        </defs>
        <use id="attribute" xlink:href="#letters" display="none"/>
        <use id="css" xlink:href="#explicit" x="20" style="display:none"/>
        <use id="chain" xlink:href="#middle" y="32"/>
        <use id="middle" xlink:href="#letters" x="40" display="none"/>
        <use id="source-off" xlink:href="#unused" x="60" display="inline"/>
        <use id="override" xlink:href="#letters" x="80" display="none" style="display:inline"/>
        <use id="visible" xlink:href="#explicit" x="100" visibility="hidden"/>)svg");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        if (pdf) {
            Extension::ExportReport report;
            outline_for_export(doc.get(), true, false, &report);
            EXPECT_TRUE(report.findings.empty()) << report.details(true);
        } else {
            for (auto id : {"attribute", "css", "chain", "middle", "source-off", "override", "visible"}) {
                auto use = cast<SPUse>(doc->getObjectById(id));
                ASSERT_TRUE(use && use->unlink()) << id;
            }
        }
        auto check = [&](SPDocument &result) {
            result.ensureUpToDate();
            for (auto id : {"attribute", "css", "chain", "middle", "source-off"}) {
                auto item = cast<SPItem>(result.getObjectById(id));
                ASSERT_TRUE(item && !is<SPUse>(item)) << id;
                EXPECT_EQ(item->style->display.computed, SP_CSS_DISPLAY_NONE) << id;
            }
            for (auto id : {"override", "visible"}) {
                auto item = cast<SPItem>(result.getObjectById(id));
                ASSERT_TRUE(item && !is<SPUse>(item)) << id;
                EXPECT_EQ(is<SPText>(item), !pdf) << id;
                EXPECT_NE(item->style->display.computed, SP_CSS_DISPLAY_NONE) << id;
                EXPECT_EQ(item->style->visibility.computed, SP_CSS_VISIBILITY_VISIBLE) << id;
            }
        };
        check(*doc);
        auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(reopened);
        check(*reopened);
    }
}

TEST_F(PdfOutlineTest, TypeOpacityAndEffectsAreAppliedOnce)
{
    for (auto method : {"object", "stroke", "pdf letters", "pdf strokes"}) {
        for (bool mixed : {false, true}) for (bool flagged : {false, true}) {
            SCOPED_TRACE(::testing::Message() << method << " mixed " << mixed << " flagged " << flagged);
            std::string body = "<defs><filter id='fx'><feOffset dx='1'/></filter></defs>"
                               "<g id='group' opacity='.5'><text x='5' y='100' id='words' "
                               "style='font-size:38px;opacity:.5;mix-blend-mode:multiply;filter:url(#fx);"
                               "fill:#123456;stroke:#000;stroke-width:2;fill-opacity:.6;stroke-opacity:.4' ";
            if (flagged) body += "transform='scale(2,1)' proof:even-stroke='true'";
            body += ">A";
            if (mixed) body += "<tspan style='opacity:.3;stroke-opacity:.2;fill-opacity:.8'>B</tspan>C";
            auto doc = document(body + "</text></g>");
            doc->ensureUpToDate();
            auto which = std::string_view(method);
            bool outlined = which == "stroke" || which == "pdf strokes";
            if (which.starts_with("pdf")) {
                outline_for_export(doc.get(), !outlined, outlined);
            } else {
                Selection set(doc.get());
                set.set(doc->getObjectById("words"));
                if (outlined) set.strokesToPaths(false, true);
                else set.toCurves(true);
            }
            doc->ensureUpToDate();
            auto g = doc->getObjectById("group");
            ASSERT_TRUE(g);
            std::vector<double> alphas;
            int filters = 0, blends = 0;
            auto collect = [&](auto &&self, SPObject &node, double alpha) -> void {
                auto style = node.style;
                if (!style) return;
                alpha *= style->opacity.as_double();
                if (style->getFilter()) ++filters;
                if (style->mix_blend_mode.value == SP_CSS_BLEND_MULTIPLY) ++blends;
                if (is<SPShape>(&node)) {
                    if (!style->fill.isNone()) alphas.push_back(alpha * style->fill_opacity.as_double());
                    if (!style->stroke.isNone()) alphas.push_back(alpha * style->stroke_opacity.as_double());
                }
                for (auto &child : node.children) self(self, child, alpha);
            };
            collect(collect, *g, 1);
            EXPECT_EQ(filters, 1);
            EXPECT_EQ(blends, 1);
            // The tspan's own opacity isn't applied, as on the canvas.
            std::vector<double> expected = mixed ? std::vector<double>{.05, .1, .1, .15, .15, .2}
                                                : std::vector<double>{.1, .15};
            std::sort(alphas.begin(), alphas.end());
            ASSERT_EQ(alphas.size(), expected.size()) << sp_repr_save_buf(doc->getReprDoc());
            for (unsigned i = 0; i < expected.size(); ++i) {
                EXPECT_NEAR(alphas[i], expected[i], .00001) << sp_repr_save_buf(doc->getReprDoc());
            }
        }
    }
}

TEST_F(PdfOutlineTest, CuttingNamesUseWholeWordsAndCamelCase)
{
    for (auto name : {"Cut", "CUT_LINES", "CutContour", "Thru-cut", "Kiss cut", "Die line", "Dieline",
                      "cuts", "cutline", "cutlines", "cutter", "cutting", "thrucut", "kisscut", "dies",
                      "dielines", "diecut", "perf", "perfs", "perforation", "crease", "creases", "score",
                      "scoreline", "fold", "foldline", "vendorCutContour", "CUTContour", "Art / Fold-line"}) {
        EXPECT_TRUE(is_cut_name(name)) << name;
    }
    for (auto name : {"", "Cutout art", "Scores 2024", "shortcut", "dielectric", "performance", "creased",
                      "cutoutArt", "folding", "scored", "cuté", "écut"}) {
        EXPECT_FALSE(is_cut_name(name)) << name;
    }
}

TEST_F(PdfOutlineTest, CuttingLayersAndSpotStrokesAreExempt)
{
    auto doc = document(R"svg(<defs><linearGradient id='ink' inkscape:swatch='solid' proof:ink='CutContour'
      proof:ink-alternate='#ff00ff'><stop stop-color='#ff00ff'/></linearGradient></defs>
      <g inkscape:groupmode='layer' inkscape:label='CutContour'><g inkscape:groupmode='layer' inkscape:label='Inside'>
        <path id='cut' d='M10 10H100' style='fill:none;stroke:black;stroke-width:2'/></g></g>
      <path id='ink-cut' d='M10 30H100' style='fill:none;stroke:url(#ink);stroke-width:2'/>
      <g style='fill:none;stroke:url(#ink);stroke-width:2'><path id='inherited-cut' d='M10 35H100'/>
        <path id='override' d='M10 40H100' style='stroke:black'/></g>
      <g inkscape:label='CutContour'><path id='ordinary' d='M10 50H100' style='fill:none;stroke:black;stroke-width:2'/></g>
      <rect id='fill' x='10' y='70' width='50' height='20' fill='red'/>)svg");
    ASSERT_TRUE(doc);
    auto before = sp_repr_save_buf(doc->getReprDoc());
    auto copy = doc->copy();
    outline_for_export(copy.get(), false, true);
    ASSERT_TRUE(copy->getObjectById("cut"));
    ASSERT_TRUE(copy->getObjectById("ink-cut"));
    ASSERT_TRUE(copy->getObjectById("ordinary"));
    ASSERT_TRUE(copy->getObjectById("inherited-cut"));
    ASSERT_TRUE(copy->getObjectById("override"));
    EXPECT_EQ(strokes(copy->getObjectById("cut")), 1u);
    EXPECT_EQ(strokes(copy->getObjectById("ink-cut")), 1u);
    EXPECT_EQ(strokes(copy->getObjectById("ordinary")), 0u);
    EXPECT_EQ(strokes(copy->getObjectById("inherited-cut")), 1u);
    EXPECT_EQ(strokes(copy->getObjectById("override")), 0u);
    EXPECT_TRUE(copy->getObjectById("fill"));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(PdfOutlineTest, TextOnCuttingLayersAndInCuttingInksStaysText)
{
    auto doc = document(R"svg(<defs><linearGradient id='ink' inkscape:swatch='solid' proof:ink='CutContour'
      proof:ink-alternate='#ff00ff'><stop stop-color='#ff00ff'/></linearGradient></defs>
      <g inkscape:groupmode='layer' inkscape:label='Die line'><g>
        <text id='cut' x='10' y='30'>CUT</text></g></g>
      <text id='ink-cut' x='10' y='60' style='stroke:url(#ink)'>INK</text>
      <text id='span-cut' x='10' y='90'>A<tspan style='stroke:url(#ink)'>B</tspan></text>
      <text id='ordinary' x='10' y='120'>OUTLINE</text>)svg");
    ASSERT_TRUE(doc);
    outline_for_export(doc.get(), true, true);
    EXPECT_TRUE(is<SPText>(doc->getObjectById("cut")));
    EXPECT_TRUE(is<SPText>(doc->getObjectById("ink-cut")));
    EXPECT_TRUE(is<SPText>(doc->getObjectById("span-cut")));
    ASSERT_TRUE(doc->getObjectById("ordinary"));
    EXPECT_FALSE(is<SPText>(doc->getObjectById("ordinary")));
}

TEST_F(PdfOutlineTest, CuttingCloneKeepsItsStrokeWhenItsSourceIsOutlined)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/options/transform/stroke", false);
    auto doc = document(R"svg(<path id='source' d='M10 10H80' style='fill:none;stroke:black;stroke-width:2'/>
      <use id='ordinary' xlink:href='#source' y='30'/>
      <g inkscape:groupmode='layer' inkscape:label='Cut'><use id='cut' xlink:href='#source' y='60'/></g>)svg");
    ASSERT_TRUE(doc);
    outline_for_export(doc.get(), false, true);
    ASSERT_TRUE(doc->getObjectById("source"));
    ASSERT_TRUE(doc->getObjectById("ordinary"));
    ASSERT_TRUE(doc->getObjectById("cut"));
    EXPECT_EQ(strokes(doc->getObjectById("source")), 0u);
    EXPECT_EQ(strokes(doc->getObjectById("ordinary")), 0u);
    EXPECT_EQ(strokes(doc->getObjectById("cut")), 1u);
    EXPECT_FALSE(prefs->getBool("/options/transform/stroke"));
}

TEST_F(PdfOutlineTest, StrokeOptionLeavesUnstrokedTextAlone)
{
    auto doc = document("<text id='text' x='10' y='30'>LIVE</text>");
    ASSERT_TRUE(doc);
    outline_for_export(doc.get(), false, true);
    EXPECT_TRUE(is<SPText>(doc->getObjectById("text")));
}

TEST_F(PdfOutlineTest, WideStrokesInsideClipPathsKeepTheirGeometry)
{
    auto doc = document(R"svg(<defs><clipPath id='clip'><g>
      <rect id='clip-rect' x='30' y='40' width='80' height='50' style='stroke:black;stroke-width:30'/>
      </g></clipPath><mask id='mask'><rect id='mask-rect' width='200' height='200'
      style='fill:white;stroke:black;stroke-width:10'/></mask></defs>
      <rect width='200' height='200' fill='blue' clip-path='url(#clip)'/>)svg");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto clip = cast<SPClipPath>(doc->getObjectById("clip"));
    ASSERT_TRUE(clip);
    auto const bounds = clip->geometricBounds(Geom::Affine());
    ASSERT_TRUE(bounds);
    outline_for_export(doc.get(), false, true);
    auto rect = cast<SPRect>(doc->getObjectById("clip-rect"));
    ASSERT_TRUE(rect);
    EXPECT_EQ(strokes(rect), 1u);
    EXPECT_DOUBLE_EQ(rect->style->stroke_width.computed, 30);
    EXPECT_EQ(clip->geometricBounds(Geom::Affine()), bounds);
    ASSERT_TRUE(doc->getObjectById("mask-rect"));
    EXPECT_EQ(strokes(doc->getObjectById("mask-rect")), 0u);
}

TEST_F(PdfOutlineTest, TextInsideClipPathsCanStillBecomeCurves)
{
    auto doc = document(R"svg(<defs><clipPath id='clip'><text id='clip-text' x='10' y='30'
      style='font-family:Arial;font-size:20px;stroke:black;stroke-width:10'>CLIP</text></clipPath></defs>
      <rect width='200' height='200' fill='blue' clip-path='url(#clip)'/>)svg");
    ASSERT_TRUE(doc);
    outline_for_export(doc.get(), true, true);
    auto text = doc->getObjectById("clip-text");
    ASSERT_TRUE(text);
    EXPECT_FALSE(is<SPText>(text));
    EXPECT_GT(strokes(text), 0u);
}

} // namespace
