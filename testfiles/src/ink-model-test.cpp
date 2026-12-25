// SPDX-License-Identifier: GPL-2.0-or-later
#include <future>
#include <gtest/gtest.h>
#include "colors/ink/paint-resolver.h"
#include "colors/document-cms.h"
#include "colors/cms/profile.h"
#include "doc-per-case-test.h"
#include "document.h"
#include "document-undo.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "ui/dialog/overprint-controls.h"
#include "text-editing.h"
#include "object/sp-object.h"
#include "xml/repr.h"

namespace {
using namespace Inkscape;
using namespace Inkscape::Ink;

struct InkModelTest : DocPerCaseTest {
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
};

TEST_F(InkModelTest, NameAndSolidAreIndependentOfTint)
{
    load(R"svg(<defs>
      <linearGradient id="zero" proof:ink="Été" proof:ink-alternate="device-cmyk(0 .6 1 0)" proof:ink-tint="0"/>
      <linearGradient id="pale" proof:ink="Été" proof:ink-alternate="device-cmyk(0 .6 1 0)" proof:ink-tint=".25"/>
      <linearGradient id="cap" proof:ink="Ink" proof:ink-alternate="#000000"/>
      <linearGradient id="lower" proof:ink="ink" proof:ink-alternate="#000000"/>
      <linearGradient id="reg" proof:ink="All"/><linearGradient id="skip" proof:ink="None"/>
      <linearGradient id="bad" proof:ink=""/>
    </defs>)svg");
    auto table = InkTable::build(*doc);
    EXPECT_EQ(doc->getDocumentCMS().inkTable(), table);
    ASSERT_EQ(table->inks().size(), 7u);
    EXPECT_EQ(table->find("Black"), Black);
    EXPECT_EQ(table->find("Ink"), 4u);
    EXPECT_EQ(table->find("ink"), 5u);
    EXPECT_EQ(table->find("Été"), 6u);
    EXPECT_FALSE(table->find("All"));
    EXPECT_FALSE(table->find("None"));
    ASSERT_TRUE(table->inks()[6].canonical);
    EXPECT_EQ(table->inks()[6].canonical->carrier, "zero");
    EXPECT_DOUBLE_EQ(table->inks()[6].canonical->alternate.solid[1], .6);
    EXPECT_TRUE(table->conflicts().empty());
    EXPECT_EQ(table->near_duplicates().size(), 1u);
    ASSERT_EQ(table->problems().size(), 1u);
    EXPECT_EQ(table->problems()[0].carrier, "bad");
}

TEST_F(InkModelTest, CanonicalAndConflictSpread)
{
    load(R"svg(<defs>
      <linearGradient id="pale" proof:ink="S" proof:ink-alternate="device-cmyk(0 .39992 1 0)" proof:ink-tint=".2"/>
      <linearGradient id="solid" proof:ink="S" proof:ink-alternate="device-cmyk(0 .4 1 0)"/>
      <linearGradient id="ramp"><stop id="stop1" proof:ink="S" proof:ink-alternate="device-cmyk(0 .40008 1 0)"/></linearGradient>
      <linearGradient id="l1" proof:ink="L" proof:ink-alternate="lab(50 0 0)"/>
      <linearGradient id="l2" proof:ink="L" proof:ink-alternate="lab(50.009 .02 0)"/>
    </defs>)svg");
    auto table = InkTable::build(*doc);
    ASSERT_EQ(table->conflicts().size(), 1u);
    auto &conflict = table->conflicts().front();
    ASSERT_EQ(conflict.seen.size(), 3u);
    EXPECT_EQ(conflict.seen[2].carrier, "stop1");
    EXPECT_EQ(table->inks()[conflict.ink].canonical->carrier, "solid");
    doc->getObjectById("l2")->getRepr()->setAttribute("proof:ink-alternate", "lab(50.011 0 0)");
    auto next = InkTable::build(*doc);
    EXPECT_NE(next->revision(), table->revision());
    EXPECT_EQ(next->conflicts().size(), 2u);
    EXPECT_EQ(table->conflicts().size(), 1u);
}

ItemPaint const &item(InkSnapshot const &snapshot, std::string_view id)
{
    for (auto const &entry : snapshot.items) if (!entry.cloned && entry.id == id) return entry;
    throw std::runtime_error("Missing item " + std::string(id));
}

constexpr EffectiveSpaces device{EffectiveSpace::DeviceCMYK, EffectiveSpace::DeviceCMYK};

TEST_F(InkModelTest, PaintedZeroAndAbsentAreDifferent)
{
    load(R"svg(<defs>
      <linearGradient id="s" inkscape:swatch="solid" proof:ink="S" proof:ink-tint="0"
        proof:ink-alternate="device-cmyk(.5 0 0 0)"><stop stop-color="white"/></linearGradient>
      <linearGradient id="c" inkscape:swatch="solid" proof:ink="Cyan" proof:ink-tint="0"
        proof:ink-alternate="device-cmyk(1 0 0 0)"><stop stop-color="white"/></linearGradient>
      </defs><rect id="r" fill="url(#s)" stroke="url(#c)"/>
      <path id="k" style="fill:device-cmyk(0 0 0 1);stroke:none"/>)svg");
    auto s = InkSnapshot::capture(*doc);
    auto const &spot = std::get<InkColour>(item(*s, "r").fill.value);
    ASSERT_EQ(spot.spots.size(), 1u);
    EXPECT_EQ(spot.spots[0].tint, 0);
    auto paint = std::get<ColourantSet>(painted_colourants(spot, PaintClass::Flat, true, 1, device));
    EXPECT_TRUE(paint.contains(FirstSpot));
    EXPECT_FALSE(paint.contains(FirstSpot + 1));
    EXPECT_FALSE(paint.contains(Black));
    auto const &c = std::get<InkColour>(item(*s, "r").stroke.value);
    auto cyan = std::get<ColourantSet>(painted_colourants(c, PaintClass::Flat, true, 1, device));
    EXPECT_TRUE(cyan.contains(Cyan));
    EXPECT_FALSE(cyan.contains(Magenta));
    auto const &k = std::get<InkColour>(item(*s, "k").fill.value);
    EXPECT_EQ(k.n_process, 4u);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(item(*s, "k").stroke.value));
    auto flat = std::get<ColourantSet>(painted_colourants(k, PaintClass::Flat, true, 1, device));
    EXPECT_FALSE(flat.contains(Cyan));
    EXPECT_TRUE(flat.contains(Black));
    EXPECT_TRUE(std::get<ColourantSet>(painted_colourants(k, PaintClass::Flat, true, 0, device)).contains(Cyan));
    for (auto cls : {PaintClass::Image, PaintClass::Shading}) {
        EXPECT_TRUE(std::get<ColourantSet>(painted_colourants(k, cls, true, 1, device)).contains(Cyan));
    }
    EXPECT_TRUE(std::get<ColourantSet>(painted_colourants(k, PaintClass::Flat, false, {}, {})).contains(FirstSpot));
}

TEST(InkPresenceTest, DeviceNAndEffectiveCalibratedCMYK)
{
    InkColour mixed{};
    mixed.source = SourceSpace::DeviceN;
    mixed.named_process = 0xf;
    mixed.process[1] = 1;
    mixed.spots = {{FirstSpot, .5}, {FirstSpot + 1, 0}};
    auto set = std::get<ColourantSet>(painted_colourants(mixed, PaintClass::Flat, true, 1, device));
    EXPECT_TRUE(set.contains(Cyan));
    EXPECT_TRUE(set.contains(FirstSpot + 1));
    EXPECT_FALSE(set.contains(FirstSpot + 2));
    PressTarget press;
    press.plates = std::vector<InkId>{FirstSpot};
    EXPECT_TRUE(std::holds_alternative<UnknownPaint>(painted_colourants(mixed, PaintClass::Flat, true, 1, device, press)));
    InkColour icc{};
    icc.source = SourceSpace::IccCMYK;
    icc.n_process = 4;
    icc.process[1] = 1;
    EXPECT_TRUE(std::holds_alternative<UnknownPaint>(painted_colourants(icc, PaintClass::Flat, true, 1, {})));
    EXPECT_TRUE(std::holds_alternative<UnknownPaint>(painted_colourants(icc, PaintClass::Flat, true, {}, device)));
    EXPECT_FALSE(std::get<ColourantSet>(painted_colourants(icc, PaintClass::Flat, true, 1, device)).contains(Cyan));
    for (auto spaces : {EffectiveSpaces{EffectiveSpace::Other, EffectiveSpace::DeviceCMYK},
                        EffectiveSpaces{EffectiveSpace::DeviceCMYK, EffectiveSpace::Other}}) {
        EXPECT_TRUE(std::get<ColourantSet>(painted_colourants(icc, PaintClass::Flat, true, 1, spaces)).contains(Cyan));
    }
}

TEST_F(InkModelTest, ExplicitTableAndReservedNames)
{
    load(R"svg(<defs><proof:inks><proof:ink id="spec" name="S" alternate="lab(60 10 20)" role="White"/>
      <proof:ink id="first" name="T" alternate="#ff0000" role="Cut"/>
      <proof:ink id="second" name="T" alternate="#ff0000" role="Varnish"/></proof:inks>
      <linearGradient id="s" proof:ink="S" proof:ink-alternate="device-cmyk(.2 0 0 0)"/>
      <linearGradient id="a" inkscape:swatch="solid" proof:ink="All" proof:ink-tint=".3"><stop/></linearGradient>
      <linearGradient id="n" inkscape:swatch="solid" proof:ink="None"><stop/></linearGradient>
      </defs><rect id="r" fill="url(#a)" stroke="url(#n)"/>)svg");
    auto s = InkSnapshot::capture(*doc);
    auto table = s->context.inks;
    ASSERT_EQ(table->conflicts().size(), 2u);
    EXPECT_EQ(table->conflicts()[1].seen[1].properties->role, InkRole::Varnish);
    EXPECT_EQ(table->inks()[FirstSpot + 1].role, InkRole::Cut);
    auto const &def = table->inks()[FirstSpot];
    EXPECT_EQ(def.role, InkRole::White);
    EXPECT_EQ(def.canonical->alternate.space, SourceSpace::Lab);
    EXPECT_NEAR(def.canonical->alternate.solid[2], 20, 1e-9);
    auto const &all = std::get<InkColour>(item(*s, "r").fill.value);
    EXPECT_EQ(all.tint_all, .3);
    EXPECT_TRUE(std::get<ColourantSet>(painted_colourants(all, PaintClass::Flat, true, 1, device)).all_spots);
    auto const &none = std::get<InkColour>(item(*s, "r").stroke.value);
    EXPECT_TRUE(std::get<ColourantSet>(painted_colourants(none, PaintClass::Flat, false, 0, device)).skip);
}

TEST_F(InkModelTest, SpanCascadeStopsAtText)
{
    load(R"svg(<g proof:overprint="stroke" proof:overprint-mode="0">
      <rect id="r"/><text id="a" proof:overprint="fill stroke" fill="device-cmyk(0 .6 1 0)" fill-opacity=".4">
      <tspan id="one">A<tspan id="two" proof:overprint="stroke" proof:overprint-mode="0" stroke="lab(55 14 32)">
      <tspan id="three" fill="device-cmyk(.2 0 0 0)">B</tspan></tspan></tspan></text>
      <text><tspan id="other">C</tspan></text>
      <flowRoot proof:overprint="fill"><flowPara><flowSpan id="flow">D</flowSpan></flowPara></flowRoot>
      </g>)svg");
    auto s = InkSnapshot::capture(*doc);
    EXPECT_FALSE(item(*s, "r").overprint.stroke);
    EXPECT_FALSE(item(*s, "other").overprint.stroke);
    EXPECT_TRUE(item(*s, "flow").overprint.fill);
    EXPECT_FALSE(item(*s, "flow").overprint.stroke);
    auto const &first = item(*s, "one");
    EXPECT_TRUE(first.overprint.fill && first.overprint.stroke);
    EXPECT_FALSE(first.overprint.mode);
    EXPECT_EQ(std::get<InkColour>(first.fill.value).process[1], .6);
    auto const &leaf = item(*s, "three");
    EXPECT_FALSE(leaf.overprint.fill);
    EXPECT_TRUE(leaf.overprint.stroke);
    EXPECT_EQ(leaf.overprint.mode, 0u);
    EXPECT_EQ(std::get<InkColour>(leaf.fill.value).process[0], .2);
    EXPECT_NEAR(leaf.fill.alpha, .4, 1e-6);
    EXPECT_EQ(std::get<InkColour>(leaf.stroke.value).source, SourceSpace::Lab);
}

TEST_F(InkModelTest, CloneShadowStylesArePerInstance)
{
    load(R"svg(<defs><rect id="source" width="5" height="5"/></defs>
      <use id="red" xlink:href="#source" fill="#ff0000"/>
      <use id="blue" xlink:href="#source" fill="#0000ff"/>
      <use id="lost" xlink:href="#absent"/>)svg");
    auto s = InkSnapshot::capture(*doc);
    unsigned count = 0;
    for (auto const &child : s->items) {
        if (!child.cloned || child.id != "source") continue;
        ASSERT_TRUE(child.parent);
        auto const &parent = s->items[*child.parent];
        auto const &colour = std::get<InkColour>(child.fill.value);
        EXPECT_EQ(colour.process[0], parent.id == "red" ? 1 : 0);
        EXPECT_EQ(colour.process[2], parent.id == "blue" ? 1 : 0);
        ++count;
    }
    EXPECT_EQ(count, 2u);
    EXPECT_TRUE(std::holds_alternative<UnknownPaint>(item(*s, "lost").fill.value));
}

TEST_F(InkModelTest, PatternAndGradientRetainOriginalMembership)
{
    load(R"svg(<defs>
      <linearGradient id="vector">
        <stop id="original" stop-color="device-cmyk(0 0 0 0)" stop-opacity=".75" proof:gradient-midpoint=".3"
            proof:ink="S" proof:ink-alternate="device-cmyk(1 0 0 0)" proof:ink-tint="0"/>
        <stop offset="1" stop-color="device-cmyk(0 1 0 0)"/>
      </linearGradient>
      <linearGradient xlink:href="#vector" id="g" gradientTransform="translate(3,5)"/>
      <pattern id="tile" width="1" height="1"><rect id="stripe" fill="url(#g)"/></pattern>
      <pattern id="p" xlink:href="#tile"/>
      </defs><rect id="r" fill="url(#p)" stroke="url(#g)" stroke-opacity=".5"/>)svg");
    auto s = InkSnapshot::capture(*doc);
    auto const &r = item(*s, "r");
    EXPECT_EQ(std::get<PatternRef>(r.fill.value).content_id, "tile");
    auto gradient = std::get<std::shared_ptr<InkGradient const>>(r.stroke.value);
    EXPECT_EQ(gradient, std::get<std::shared_ptr<InkGradient const>>(item(*s, "stripe").fill.value));
    EXPECT_NEAR(r.stroke.alpha, .5, 1e-6);
    EXPECT_EQ(gradient->transform[4], 3);
    ASSERT_EQ(gradient->stops.size(), 2u);
    ASSERT_EQ(gradient->spots.size(), 1u);
    EXPECT_EQ(gradient->process, SourceSpace::DeviceCMYK);
    EXPECT_NEAR(gradient->stops[0].alpha, .75, 1e-6);
    EXPECT_EQ(gradient->stops[0].midpoint, .3);
    ASSERT_EQ(gradient->stops[0].colour.spots.size(), 1u);
    EXPECT_EQ(gradient->stops[0].colour.spots[0].tint, 0);
    EXPECT_TRUE(gradient->stops[1].colour.spots.empty());
    doc->getObjectById("original")->getRepr()->setAttribute("proof:ink-tint", ".8");
    doc->getObjectById("original")->getRepr()->setAttribute("stop-color", "device-cmyk(.8 0 0 0)");
    auto next = InkSnapshot::capture(*doc);
    EXPECT_NE(next->revision, s->revision);
    EXPECT_EQ(std::get<std::shared_ptr<InkGradient const>>(item(*next, "r").stroke.value)->stops[0].colour.spots[0].tint, .8);
    EXPECT_EQ(gradient->stops[0].colour.spots[0].tint, 0);

    // An external SVG edit can leave stale metadata. It cannot supply a plate
    // or a conflicting definition, even if another gradient uses that name.
    doc->getObjectById("original")->getRepr()->setAttribute("stop-color", "device-cmyk(0 1 0 0)");
    doc->ensureUpToDate();
    EXPECT_FALSE(InkTable::build(*doc)->find("S"));
    auto changed = InkSnapshot::capture(*doc);
    auto const paint = std::get<std::shared_ptr<InkGradient const>>(item(*changed, "r").stroke.value);
    EXPECT_TRUE(paint->spots.empty());
    EXPECT_TRUE(paint->stops[0].colour.spots.empty());
}

TEST_F(InkModelTest, MissingSourcesNeverBecomePaper)
{
    load(R"svg(<defs>
      <linearGradient id="g" proof:gradient-method="oklab">
        <stop proof:ink="Ink" proof:ink-alternate="#ff0000"/><stop offset="1"/>
      </linearGradient>
      <linearGradient id="bad" inkscape:swatch="solid" proof:ink="Ink" proof:ink-tint="bad"
          proof:ink-alternate="#ff0000"><stop/></linearGradient>
      </defs>
      <rect id="a" fill="url(#absent)" stroke="url(#bad)"/>
      <rect id="b" fill="url(#g)" stroke="#ff0000 icc-color(Missing, 0.1, 0.2, 0.3)" proof:overprint-mode="8"/>
      <rect id="c" fill="context-stroke"/>
      <text fill="url(#absent)"><tspan id="d">Missing</tspan></text>)svg");
    auto s = InkSnapshot::capture(*doc);
    for (auto id : {"a", "b", "c"}) {
        auto const &r = item(*s, id);
        ASSERT_TRUE(std::holds_alternative<UnknownPaint>(r.fill.value)) << id;
        EXPECT_FALSE(std::get<UnknownPaint>(r.fill.value).reason.empty());
        if (id[0] != 'c') EXPECT_TRUE(std::holds_alternative<UnknownPaint>(r.stroke.value)) << id;
    }
    EXPECT_FALSE(item(*s, "b").overprint.unknown.empty());
    EXPECT_TRUE(std::holds_alternative<UnknownPaint>(item(*s, "d").fill.value));
}

TEST_F(InkModelTest, WorkerOwnsColourAndProfileAfterDocumentIsGone)
{
    load("<rect id='a' fill='#ff0000'/>");
    auto profile = Colors::CMS::Profile::create_linearrgb();
    auto bytes = profile->dumpData();
    doc->getDocumentCMS().addProfile(profile, "TestRGB", Colors::RenderingIntent::PERCEPTUAL);
    auto r = doc->getObjectById("a");
    r->setAttribute("style", "fill:#ff0000 icc-color(TestRGB, 0.2, 0.3, 0.4);opacity:0.5");
    auto old = InkSnapshot::capture(*doc);
    r->setAttribute("style", "fill:#00ff00;opacity:1");
    auto changed = InkSnapshot::capture(*doc);
    EXPECT_EQ(std::get<InkColour>(item(*changed, "a").fill.value).process[1], 1.);
    EXPECT_NE(old->revision, changed->revision);
    doc.reset();
    profile.reset();
    EXPECT_TRUE(std::async(std::launch::async, [old, bytes] {
        auto const &entry = item(*old, "a");
        auto const &colour = std::get<InkColour>(entry.fill.value);
        return colour.source == SourceSpace::IccRGB && colour.profile && *colour.profile == bytes &&
               colour.process[0] == .2 && colour.process[1] == .3 && std::abs(entry.opacity - .5) < 1e-6;
    }).get());
}

TEST_F(InkModelTest, AssignedProfileDoesNotEraseSourceOrTag)
{
    load("<g id='parent'><rect id='child'/></g><rect id='rgb'/>");
    auto profile = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(profile);
    doc->getDocumentCMS().addProfile(profile, "Press", Colors::RenderingIntent::RELATIVE_COLORIMETRIC);
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    doc->getReprRoot()->setAttribute("proof:color-profile", "Press");
    doc->getObjectById("parent")->setAttribute("style",
        "fill:device-cmyk(.2 .3 0 0);stroke:#000000 icc-color(Press, 0.2, 0.3, 0, 0)");
    doc->getObjectById("rgb")->setAttribute("fill", "#ff0000");
    auto bytes = std::make_shared<std::vector<unsigned char>>(profile->dumpData());
    auto s = InkSnapshot::capture(*doc, {bytes, {}});
    bytes->clear();
    ASSERT_TRUE(s->context.colour.assigned);
    EXPECT_EQ(*s->context.target.cmyk, *s->context.colour.assigned);
    EXPECT_TRUE(s->context.colour.black_point_compensation);
    auto const &child = item(*s, "child");
    auto const &flat = std::get<InkColour>(child.fill.value);
    EXPECT_EQ(flat.source, SourceSpace::DeviceCMYK);
    EXPECT_EQ(flat.process[0], .2);
    auto const &tagged = std::get<InkColour>(child.stroke.value);
    EXPECT_EQ(tagged.source, SourceSpace::DeviceCMYK);
    auto other = *tagged.profile;
    EXPECT_TRUE(press_numbers(s->context.colour.assigned, other));
    other.back() ^= 1;
    EXPECT_FALSE(press_numbers(s->context.colour.assigned, other));
    EXPECT_EQ(tagged.profile, s->context.colour.assigned);
    EXPECT_EQ(tagged.process, flat.process);
    auto const &rgb = std::get<InkColour>(item(*s, "rgb").fill.value);
    EXPECT_EQ(rgb.source, SourceSpace::IccRGB);
    EXPECT_EQ(rgb.profile, s->context.colour.srgb);
    EXPECT_EQ(rgb.process[0], 1.);
}

TEST_F(InkModelTest, UnknownDocumentAssignmentAndDifferentProfileBytes)
{
    load(R"svg(<defs>
      <linearGradient id="a" proof:ink="A" proof:ink-alternate="#000000 icc-color(First, 0.2, 0.3, 0.4)"/>
      <linearGradient id="b" proof:ink="A" proof:ink-alternate="#000000 icc-color(Second, 0.2, 0.3, 0.4)"/>
      </defs><rect id="r" fill="red"/>)svg");
    auto &cms = doc->getDocumentCMS();
    auto profile = Colors::CMS::Profile::create_srgb();
    cms.addProfile(profile, "First", Colors::RenderingIntent::PERCEPTUAL);
    cms.addProfile(Colors::CMS::Profile::create_linearrgb(), "Second", Colors::RenderingIntent::PERCEPTUAL);
    auto table = cms.inkTable();
    ASSERT_TRUE(table->problems().empty());
    ASSERT_EQ(table->conflicts().size(), 1u);
    cms.addProfile(profile, "Alias", Colors::RenderingIntent::PERCEPTUAL);
    doc->getObjectById("b")->getRepr()->setAttribute("proof:ink-alternate", "#000000 icc-color(Alias, 0.2, 0.3, 0.4)");
    doc->getReprRoot()->setAttribute("proof:color-profile", "Absent");
    auto s = InkSnapshot::capture(*doc);
    EXPECT_TRUE(s->context.inks->problems().empty());
    EXPECT_TRUE(s->context.inks->conflicts().empty());
    EXPECT_FALSE(s->context.colour.unknown.empty());
    EXPECT_TRUE(std::holds_alternative<UnknownPaint>(item(*s, "r").fill.value));
}

using namespace Inkscape::UI::Dialog;

TEST_F(InkModelTest, TextFlagsReplaceOnlyWithinStory)
{
    load(R"svg(<g proof:overprint="fill stroke" proof:overprint-mode="0">
      <text id="t"><tspan id="a">a</tspan><tspan proof:overprint="stroke" proof:overprint-mode="1">
      <tspan id="b">b</tspan><tspan id="c" proof:overprint="none">c</tspan>
      <tspan id="d" proof:overprint="fill" proof:overprint-mode="0">d</tspan></tspan></text></g>)svg");
    auto get = [&](char const *id) { return PaintResolver::overprint(*doc->getObjectById(id)); };
    EXPECT_FALSE(get("a").fill || get("a").stroke || get("a").mode);
    EXPECT_TRUE(get("b").stroke && !get("b").fill);
    EXPECT_FALSE(get("c").fill || get("c").stroke);
    EXPECT_EQ(get("c").mode, 1u);
    EXPECT_TRUE(get("d").fill && !get("d").stroke);
    EXPECT_EQ(get("d").mode, 0u);
}

TEST_F(InkModelTest, MixedPaintOneUndoAndWhite)
{
    load(R"svg(<rect id="a" proof:overprint="stroke" fill="device-cmyk(0 0 0 0)"/>
      <rect id="b" proof:overprint="fill" fill="device-cmyk(1 0 0 0)"/>
      <g id="group"><rect id="rgb" fill="red" proof:overprint="fill"/></g>
      <g opacity=".5"><rect id="faded" fill="device-cmyk(1 0 0 0)" proof:overprint="fill"/></g>)svg");
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    doc->ensureUpToDate();
    DocumentUndo::done(doc.get(), RC_("Undo", "Set up"), "");
    auto get = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id)); };
    PrintSelection both{{get("a"), get("b")}, {}};
    EXPECT_TRUE(overprint_control(both, false).mixed);
    EXPECT_FALSE(overprint_control(both, true).enabled);
    EXPECT_TRUE(overprint_control({{get("group")}, {}}, false).enabled);
    ASSERT_TRUE(set_overprint(both, false, true));
    auto state = overprint_control(both, false);
    EXPECT_TRUE(state.active && !state.mixed);
    EXPECT_NE(state.warning.find("disappear"), std::string::npos);
    EXPECT_TRUE(PaintResolver::overprint(*get("a")).stroke);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(overprint_control(both, false).mixed);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    get("a")->getRepr()->setAttribute("proof:overprint-mode", "0");
    auto warning = overprint_control(both, false).warning;
    EXPECT_EQ(warning.find("disappear"), std::string::npos);
    EXPECT_NE(warning.find("mode 0"), std::string::npos);
    EXPECT_NE(overprint_control({{get("rgb")}, {}}, false).warning.find("RGB"), std::string::npos);
    EXPECT_NE(overprint_control({{get("faded")}, {}}, false).warning.find("group"), std::string::npos);
}

TEST_F(InkModelTest, NestedGroupAndCloneEditsAreLocalAndUndoTogether)
{
    load(R"svg(<g id="source" fill="device-cmyk(1 0 0 0)" stroke="device-cmyk(0 1 0 0)">
        <rect id="first" width="4" height="4" proof:overprint="stroke"/>
        <rect id="second" width="4" height="4"/></g>
        <g id="group"><g><rect id="own" width="4" height="4" fill="device-cmyk(0 1 0 0)" proof:overprint="fill"/>
        <use id="copy" xlink:href="#source"/><use id="single" xlink:href="#second"/></g>
        <image width="2" height="2"/></g>)svg");
    doc->getReprRoot()->setAttribute("proof:color-mode", "CMYK");
    doc->ensureUpToDate();
    DocumentUndo::done(doc.get(), RC_("Undo", "Set up"), "");
    auto select = [&](char const *id) { return PrintSelection{{cast<SPItem>(doc->getObjectById(id))}, {}}; };
    auto group = select("group");
    ASSERT_TRUE(overprint_control(group, false).mixed);
    ASSERT_TRUE(set_overprint(group, false, true));
    EXPECT_FALSE(overprint_control(group, false).mixed);
    EXPECT_TRUE(overprint_control(select("copy"), true).mixed);
    EXPECT_TRUE(overprint_control(select("single"), false).active);
    EXPECT_FALSE(overprint_control(select("source"), false).active);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(overprint_control(group, false).mixed);
    EXPECT_FALSE(overprint_control(select("copy"), false).active);
    EXPECT_FALSE(overprint_control(select("single"), false).active);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_TRUE(overprint_control(select("copy"), false).active);
    ASSERT_TRUE(set_overprint(group, true, true));
    EXPECT_FALSE(overprint_control(group, true).mixed);
    EXPECT_TRUE(overprint_control(select("source"), true).mixed);
}

TEST_F(InkModelTest, CloneTickRespectsIndividualPaintAndMode)
{
    load(R"svg(<g id="source" fill="device-cmyk(1 0 0 0)" stroke="device-cmyk(0 1 0 0)">
        <rect width="4" height="4" proof:overprint-mode="0"/>
        <rect width="4" height="4" proof:overprint="stroke" proof:overprint-mode="0"/>
        <rect width="4" height="4" fill="none"/></g>
        <use id="copy" xlink:href="#source"/>)svg");
    auto copy = cast<SPUse>(doc->getObjectById("copy"));
    ASSERT_TRUE(set_overprint({{copy}, {}}, false, true));
    std::vector<Overprint> flags;
    for (auto const &child : copy->child->children) flags.push_back(PaintResolver::instance_overprint(child));
    ASSERT_EQ(flags.size(), 3u);
    EXPECT_TRUE(flags[0].fill);
    EXPECT_EQ(flags[0].mode.value_or(1), 1u);
    EXPECT_TRUE(flags[1].fill && flags[1].stroke);
    EXPECT_EQ(flags[1].mode, 0u);
    EXPECT_FALSE(flags[2].fill);
}

TEST_F(InkModelTest, FirstTickAfterAnOrdinaryImportUsesModeOne)
{
    load(R"svg(<rect id="ordinary" fill="device-cmyk(0 0 0 0)" proof:overprint-mode="0"/>)svg");
    auto item = cast<SPItem>(doc->getObjectById("ordinary"));
    ASSERT_TRUE(set_overprint({{item}, {}}, false, true));
    EXPECT_EQ(PaintResolver::overprint(*item).mode.value_or(1), 1u);
    ASSERT_TRUE(set_overprint({{item}, {}}, false, false));
    EXPECT_FALSE(PaintResolver::overprint(*item).mode);
}

TEST_F(InkModelTest, SelectedCharactersKeepOtherFlagAndSurviveUndo)
{
    load(R"svg(<text id="t" xml:space="preserve" fill="device-cmyk(0 0 1 0)" stroke="device-cmyk(0 0 0 1)"
        proof:overprint="stroke" style="font-family:Arial">é one two</text>)svg");
    auto text = cast<SPText>(doc->getObjectById("t"));
    ASSERT_TRUE(text);
    DocumentUndo::done(doc.get(), RC_("Undo", "Set up"), "");
    PrintSelection word{{text}, std::pair{5, 2}};
    PrintSelection all{{text}, {}};
    ASSERT_TRUE(set_overprint(word, false, true));
    auto check = [&] {
        doc->ensureUpToDate();
        auto &layout = text->layout;
        EXPECT_EQ(sp_te_get_string_multiline(text, layout.begin(), layout.end()).raw(), "é one two");
        EXPECT_TRUE(overprint_control(word, false).active);
        EXPECT_TRUE(overprint_control(all, false).mixed);
        EXPECT_FALSE(overprint_control(all, true).mixed);
        EXPECT_TRUE(overprint_control(all, true).active);
    };
    check();
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(overprint_control(all, false).active);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check();
    ASSERT_TRUE(set_overprint(word, true, false));
    EXPECT_TRUE(overprint_control(word, false).active);
    EXPECT_FALSE(overprint_control(word, true).active);
    EXPECT_TRUE(overprint_control(all, true).mixed);
    ASSERT_TRUE(set_overprint(all, false, false));
    EXPECT_FALSE(overprint_control(all, false).active);
    EXPECT_TRUE(overprint_control(all, true).mixed);
}

TEST_F(InkModelTest, RangeCrossesRunsAndKeepsTheWords)
{
    load(R"svg(<text id="t" fill="device-cmyk(1 0 0 0)" stroke="device-cmyk(0 0 0 1)"
       style="font-family:Arial">red <tspan proof:overprint="stroke">blue</tspan> green</text>)svg");
    auto text = cast<SPText>(doc->getObjectById("t"));
    PrintSelection middle{{text}, std::pair{2, 11}};
    ASSERT_TRUE(set_overprint(middle, false, true));
    doc->ensureUpToDate();
    auto &layout = text->layout;
    EXPECT_EQ(sp_te_get_string_multiline(text, layout.begin(), layout.end()).raw(), "red blue green");
    for (int i = 0; i < 14; ++i) {
        PrintSelection one{{text}, std::pair{i, i + 1}};
        EXPECT_EQ(overprint_control(one, false).active, i >= 2 && i < 11) << i;
        EXPECT_EQ(overprint_control(one, true).active, i >= 4 && i < 8) << i;
    }
}

} // namespace
