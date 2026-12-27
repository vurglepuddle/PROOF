// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * SVG Extension test
 *//*
 * Authors: see git history
 *
 * Copyright (C) 2020 Authors
 *
 * Released under GNU GPL version 2 or later, read the file 'COPYING' for more information
 */

#include <gtest/gtest.h>

#include <glib/gstdio.h>

#include "document.h"
#include "inkscape.h"

#include "actions/actions-svg-processing.h"
#include "extension/db.h"
#include "extension/input.h"
#include "extension/internal/svg.h"
#include "object/sp-text.h"
#include "preferences.h"
#include "style.h"
#include "xml/repr.h"

using namespace Inkscape;
using namespace Inkscape::Extension;
using namespace Inkscape::Extension::Internal;
using namespace std::literals;

class SvgExtensionTest : public ::testing::Test
{
public:
    static std::string create_file(const std::string &filename, const std::string &content)
    {
        std::stringstream path_builder;
        path_builder << "SvgExtensionTest_" << _files.size() << "_" << filename;
        std::string path = path_builder.str();
        GError *error = nullptr;
        if (!g_file_set_contents(path.c_str(), content.c_str(), content.size(), &error)) {
            std::stringstream msg;
            msg << "SvgExtensionTest::create_file failed: GError(" << error->domain << ", " << error->code << ", "
                << error->message << ")";
            g_error_free(error);
            throw std::runtime_error(msg.str());
        }
        _files.insert(path);
        return path;
    }

    static std::set<std::string> _files;

protected:
    void SetUp() override
    {
        // setup hidden dependency
        Application::create(false);
    }

    static void TearDownTestCase()
    {
        for (auto file : _files) {
            if (g_remove(file.c_str())) {
                std::cout << "SvgExtensionTest was unable to remove file: " << file << std::endl;
            }
        }
    }
};

std::set<std::string> SvgExtensionTest::_files;

// These stories contain only single-glyph ASCII letters and spaces. Distinguish
// a retained character from a letter that actually supplies an outline.
static std::string painted_letters(SPText const &text)
{
    auto const &layout = text.layout;
    std::string letters;
    for (auto it = layout.begin(); it != layout.end();) {
        auto const here = it;
        it.nextCharacter();
        if (!layout.isHidden(here) && !layout.isWhitespace(here) && !layout.convertToCurves(here, it).empty()) {
            letters += static_cast<char>(layout.characterAt(here));
        }
    }
    return letters;
}

static std::unique_ptr<SPDocument> fallback_copy(SPDocument &doc)
{
    // Like Output::save, run the action on a live copy using the original layout.
    auto copy = doc.copy();
    copy->ensureUpToDate();
    insert_text_fallback(copy->getReprRoot(), &doc);
    copy->ensureUpToDate();
    return copy;
}

TEST_F(SvgExtensionTest, AuthoredVisibilitySurvivesTextFallback)
{
    auto doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" width="300" height="200">
  <defs><rect id="frame" width="250" height="100"/></defs>
  <text id="point" x="5" y="20">A<tspan style="visibility:hidden">X</tspan>B</text>
  <text id="inline" x="5" y="50"
        style="inline-size:250px">A<tspan x="15" y="50" style="visibility:hidden">X</tspan>B</text>
  <text id="flow" xml:space="preserve"
        style="shape-inside:url(#frame)">A<tspan x="15" y="30" style="visibility:hidden">X</tspan>B</text>
</svg>)svg"sv);
    for (int pass = 0; pass <= 2; ++pass) {
        SCOPED_TRACE(pass);
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        for (auto id : {"point", "inline", "flow"}) {
            SCOPED_TRACE(id);
            auto text = cast<SPText>(doc->getObjectById(id));
            ASSERT_TRUE(text);
            auto const &layout = text->layout;
            ASSERT_EQ(layout.iteratorToCharIndex(layout.end()), 3);
            EXPECT_EQ(layout.characterAt(layout.charIndexToIterator(1)), 'X');
            EXPECT_EQ(painted_letters(*text), "AB");
        }
        if (pass < 2) {
            auto const svg = sp_repr_save_buf(fallback_copy(*doc)->getReprDoc());
            doc = SPDocument::createNewDocFromMem(svg.raw());
        }
    }
}

TEST_F(SvgExtensionTest, FallbackKeepsHiddenSubtreesEditable)
{
    auto doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" width="300" height="200">
  <text id="nest" x="5" y="20" style="inline-size:250px">A<tspan visibility="hidden"><tspan>B</tspan><tspan
      visibility="visible">C</tspan></tspan>D</text>
  <text id="alpha" x="5" y="50" style="inline-size:250px">A<tspan opacity="0"><tspan
      id="child" opacity="1">B</tspan></tspan>C</text>
  <text id="absent" x="5" y="80" style="inline-size:250px">A<tspan display="none"><tspan
      id="retained">B</tspan></tspan>C</text>
</svg>)svg"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const svg = sp_repr_save_buf(fallback_copy(*doc)->getReprDoc());
    auto reopened = SPDocument::createNewDocFromMem(svg.raw());
    ASSERT_TRUE(reopened);
    reopened->ensureUpToDate();
    auto nest = cast<SPText>(reopened->getObjectById("nest"));
    auto absent = cast<SPText>(reopened->getObjectById("absent"));
    auto alpha = reopened->getObjectById("child");
    auto retained = reopened->getObjectById("retained");
    ASSERT_TRUE(nest && absent && alpha && retained);
    EXPECT_EQ(painted_letters(*nest), "ACD");
    EXPECT_EQ(painted_letters(*absent), "AC");
    ASSERT_TRUE(alpha->parent && alpha->parent->style && retained->parent);
    EXPECT_EQ(alpha->parent->style->opacity.value, 0u);
    retained->parent->getRepr()->removeAttribute("display");
    reopened->ensureUpToDate();
    absent->rebuildLayout();
    EXPECT_EQ(painted_letters(*absent), "ABC");
}

TEST_F(SvgExtensionTest, OverflowFallbackReflowsWithoutRevealingHiddenSpan)
{
    auto doc = SPDocument::createNewDocFromMem(R"svg(
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200">
  <defs><rect id="frame" x="20" y="20" width="70" height="35"/></defs>
  <text id="story" style="font-family:monospace;font-size:20px;line-height:1.5;
        shape-inside:url(#frame);white-space:pre-wrap">HEAD <tspan style="visibility:hidden">X</tspan>TAIL</text>
</svg>)svg"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto original = cast<SPText>(doc->getObjectById("story"));
    ASSERT_TRUE(original);
    ASSERT_TRUE(original->layout.inputTruncated());
    auto copy = fallback_copy(*doc);
    auto story = copy->getObjectById("story");
    ASSERT_TRUE(story);
    auto line = story->lastChild();
    ASSERT_TRUE(line && line->style);
    EXPECT_STREQ(line->getAttribute("data-inkscape-overflow"), "true");
    EXPECT_EQ(line->style->visibility.computed, SP_CSS_VISIBILITY_HIDDEN);

    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(copy->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    reopened->ensureUpToDate();
    auto text = cast<SPText>(reopened->getObjectById("story"));
    auto frame = reopened->getObjectById("frame");
    ASSERT_TRUE(text && frame);
    auto const &layout = text->layout;
    ASSERT_TRUE(layout.inputTruncated());
    ASSERT_EQ(layout.iteratorToCharIndex(layout.end()), 10);
    EXPECT_TRUE(layout.isHidden(layout.charIndexToIterator(9)));
    frame->getRepr()->setAttribute("height", "140");
    reopened->ensureUpToDate();
    text->rebuildLayout();
    EXPECT_FALSE(layout.inputTruncated());
    ASSERT_EQ(layout.iteratorToCharIndex(layout.end()), 10);
    EXPECT_EQ(layout.characterAt(layout.charIndexToIterator(5)), 'X');
    EXPECT_EQ(painted_letters(*text), "HEADTAIL");

    auto const saved = sp_repr_save_buf(fallback_copy(*reopened)->getReprDoc()).raw();
    EXPECT_EQ(saved.find("data-inkscape-overflow"), std::string::npos);
    auto again = SPDocument::createNewDocFromMem(saved);
    ASSERT_TRUE(again);
    again->ensureUpToDate();
    auto expanded = cast<SPText>(again->getObjectById("story"));
    ASSERT_TRUE(expanded);
    EXPECT_EQ(expanded->layout.iteratorToCharIndex(expanded->layout.end()), 10);
    EXPECT_EQ(painted_letters(*expanded), "HEADTAIL");
}

TEST_F(SvgExtensionTest, openingAsLinkInImageASizelessSvgFileReturnsNull)
{
    std::string sizeless_svg_file =
        create_file("sizeless.svg",
                    "<svg><path d=\"M 71.527648,186.14229 A 740.48715,740.48715 0 0 0 696.31258,625.8041 Z\"/></svg>");
    
    Svg::init();
    Input *svg_input_extension(dynamic_cast<Input *>(db.get(SP_MODULE_KEY_INPUT_SVG))); 
    
    Preferences *prefs = Preferences::get();
    prefs->setBool("/dialogs/import/ask_svg", false);
    prefs->setString("/dialogs/import/import_mode_svg", "link");

    ASSERT_EQ(svg_input_extension->open(sizeless_svg_file.c_str(), true), nullptr);
}

TEST_F(SvgExtensionTest, hiddenSvg2TextIsSaved)
{
    constexpr auto docString = R"""(
<svg width="100" height="200">
  <defs>
    <rect id="rect1" x="0" y="0"   width="100" height="100" />
    <rect id="rect2" x="0" y="100" width="100" height="100" />
  </defs>
  <g>
    <text id="text1" style="shape-inside:url(#rect1);display:inline;">
      <tspan id="tspan1" x="0" y="0">foo</tspan>
    </text>
    <text id="text2" style="shape-inside:url(#rect2);display:none;"  >
      <tspan id="tspan2" x="0" y="0">bar</tspan>
    </text>
  </g>
</svg>
)"""sv;
    auto doc = SPDocument::createNewDocFromMem(docString);
    ASSERT_TRUE(doc);

    std::map<std::string,std::string> textMap;
    textMap["text1"] = "foo";
    textMap["text2"] = "bar";

    // otherwise the layout reports a size of 0
    for (const auto& kv : textMap) {
        auto textElement = cast<SPText>(doc->getObjectById(kv.first));
        ASSERT_TRUE(textElement);
        textElement->rebuildLayout();
    }

    Inkscape::XML::Document *rdoc = doc->getReprDoc();
    ASSERT_TRUE(rdoc);

    insert_text_fallback(rdoc->root(), doc.get());

    for(const auto& kv : textMap) {
        auto textElement = doc->getObjectById(kv.first);
        ASSERT_TRUE(textElement);
        auto tspanElement = textElement->firstChild();
        ASSERT_TRUE(tspanElement);
        auto stringElement = cast<SPString>(tspanElement->firstChild());
        ASSERT_TRUE(stringElement);
        ASSERT_EQ(kv.second, stringElement->string.raw());
    }
}
