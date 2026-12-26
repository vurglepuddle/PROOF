// SPDX-License-Identifier: GPL-2.0-or-later
#include <limits>
#include <string_view>
#include <glibmm/i18n.h>
#include <gtest/gtest.h>

#include "doc-per-case-test.h"
#include "document-undo.h"
#include "document.h"
#include "flat-ink-tint.h"
#include "object/sp-defs.h"
#include "object/sp-gradient.h"
#include "object/sp-item.h"
#include "object/sp-stop.h"
#include "style.h"
#include "xml/repr.h"

namespace {

using namespace Inkscape;
using FlatInkTint::Result;

class FlatInkTintTest : public DocPerCaseTest
{
protected:
    void SetUp() override
    {
        doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
               xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">
            <style>#locked { fill:url(#ink) !important }</style>
            <defs>
              <linearGradient id="ink" inkscape:swatch="solid" proof:ink="Ruby"
                  proof:ink-alternate="device-cmyk(0 1 0 0)" proof:ink-tint="0.5">
                <stop offset="0" style="stop-color:device-cmyk(0 0.5 0 0);stop-opacity:1"/>
              </linearGradient>
            </defs>
            <rect id="pick" width="20" height="18" fill="url(#ink)" stroke="url(#ink)"
                  style="fill-opacity:0.3;stroke-opacity:0.6;opacity:0.8;stroke-width:4"/>
            <rect id="other" width="20" height="18" x="30" fill="url(#ink)"/>
            <rect id="locked" width="20" height="18" x="60"/>
            <g fill="url(#ink)"><path id="inherited" d="M0,0h12v8Z"/></g>
          </svg>)svg"));
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        item = cast<SPItem>(doc->getObjectById("pick"));
        ink = cast<SPGradient>(doc->getObjectById("ink"));
        ASSERT_TRUE(item && ink);
        original = FlatInkTint::inspect(item, true, ink);
        ASSERT_TRUE(original);
    }

    SPGradient *paint(bool fill) const
    {
        return cast<SPGradient>(fill ? item->style->getFillPaintServer() : item->style->getStrokePaintServer());
    }

    std::unique_ptr<SPDocument> doc;
    SPItem *item = nullptr;
    SPGradient *ink = nullptr;
    std::optional<SpotInk::Ink> original;
};

TEST_F(FlatInkTintTest, OnlyOnePaintAndOneUndo)
{
    auto const other = cast<SPItem>(doc->getObjectById("other"));
    ASSERT_TRUE(other && FlatInkTint::inspect(item, false, ink));
    auto const alpha = item->style->opacity.as_double();
    auto const fill = item->style->fill_opacity.as_double();
    auto const stroke = item->style->stroke_opacity.as_double();
    ASSERT_EQ(FlatInkTint::apply(item, false, ink, *original, .25), Result::Changed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Change stroke tint"), "");
    doc->ensureUpToDate();
    auto const changed = paint(false);
    ASSERT_TRUE(changed && changed != ink);
    auto const tint = FlatInkTint::inspect(item, false, changed);
    ASSERT_TRUE(tint);
    EXPECT_EQ(tint->tint, .25);
    EXPECT_EQ(tint->alternate.getValues(), original->alternate.getValues());
    EXPECT_TRUE(SpotInk::shows(*tint, changed->getFirstStop()->getColor()));
    EXPECT_EQ(paint(true), ink);
    EXPECT_EQ(other->style->getFillPaintServer(), ink);
    EXPECT_STREQ(ink->getAttribute("proof:ink-tint"), "0.5");
    EXPECT_EQ(item->style->opacity.as_double(), alpha);
    EXPECT_EQ(item->style->fill_opacity.as_double(), fill);
    EXPECT_EQ(item->style->stroke_opacity.as_double(), stroke);
    EXPECT_EQ(item->style->stroke_width.computed, 4);
    std::string const id = changed->getId();
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_EQ(paint(false), ink);
    EXPECT_FALSE(doc->getObjectById(id));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_EQ(paint(false), doc->getObjectById(id));
}

TEST_F(FlatInkTintTest, ExactReuseAndReload)
{
    // These differ from canonical existing swatches by 0.0001 percentage points.
    for (double amount : {1., .999999, .500001, 0.}) {
        for (bool fill : {true, false}) {
            auto previous = paint(fill);
            auto before = FlatInkTint::inspect(item, fill, previous);
            ASSERT_TRUE(before);
            ASSERT_EQ(FlatInkTint::apply(item, fill, previous, *before, amount), Result::Changed);
            doc->ensureUpToDate();
            auto after = FlatInkTint::inspect(item, fill, paint(fill));
            ASSERT_TRUE(after);
            EXPECT_EQ(after->tint, amount);
        }
        EXPECT_EQ(paint(true), paint(false));
        auto const saved = sp_repr_save_buf(doc->getReprDoc());
        auto copy = SPDocument::createNewDocFromMem(saved.raw());
        ASSERT_TRUE(copy);
        copy->ensureUpToDate();
        auto shape = cast<SPItem>(copy->getObjectById("pick"));
        auto target = cast<SPGradient>(copy->getObjectById(paint(true)->getId()));
        auto after = FlatInkTint::inspect(shape, true, target);
        ASSERT_TRUE(after);
        EXPECT_EQ(after->tint, amount);
    }
}

TEST_F(FlatInkTintTest, RefusalsLeaveTheDocumentAlone)
{
    auto locked = cast<SPItem>(doc->getObjectById("locked"));
    auto inherited = cast<SPItem>(doc->getObjectById("inherited"));
    ASSERT_TRUE(locked && inherited);
    auto before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(FlatInkTint::apply(item, true, ink, *original, .5), Result::Unchanged);
    EXPECT_EQ(FlatInkTint::apply(item, true, nullptr, *original, .2), Result::Stale);
    EXPECT_EQ(FlatInkTint::apply(locked, true, ink, *original, .2), Result::Unsupported);
    EXPECT_FALSE(FlatInkTint::inspect(inherited, true, ink));
    for (double amount : {-.1, 1.1, std::numeric_limits<double>::quiet_NaN()}) {
        EXPECT_EQ(FlatInkTint::apply(item, true, ink, *original, amount), Result::Unsupported);
    }
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);

    ink->setAttribute("proof:ink-tint", "0.500001");
    before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(FlatInkTint::apply(item, true, ink, *original, .2), Result::Stale);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(FlatInkTintTest, RejectsRecolouredOrConflictingTarget)
{
    auto requested = *original;
    requested.tint = .25;
    auto id = SpotInk::ensure(doc.get(), requested);
    auto stale = cast<SPGradient>(doc->getObjectById(id));
    ASSERT_TRUE(stale && stale->getFirstStop());
    stale->getFirstStop()->setAttribute("style", "stop-color:blue");
    doc->ensureUpToDate();
    auto before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(FlatInkTint::apply(item, true, ink, *original, .25), Result::Unsupported);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);

    SpotInk::ensure(doc.get(), {"Ruby", Colors::Color(0x0000ffff), .4});
    doc->ensureUpToDate();
    before = sp_repr_save_buf(doc->getReprDoc());
    // Panel refresh still reads this shape's ink. Applying a new tint must
    // catch the conflict even when no swatch at the requested tint exists.
    auto const shown = FlatInkTint::inspect(item, true, ink);
    ASSERT_TRUE(shown);
    EXPECT_EQ(shown->tint, original->tint);
    EXPECT_EQ(shown->alternate.getValues(), original->alternate.getValues());
    EXPECT_EQ(FlatInkTint::apply(item, true, ink, *shown, .7), Result::Conflict);
    EXPECT_EQ(FlatInkTint::apply(item, true, ink, *original, .4), Result::Conflict);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

} // namespace
