// SPDX-License-Identifier: GPL-2.0-or-later
/// What a path command makes of an object prints as the object did.
#include "doc-per-case-test.h"
#include "object/object-set.h"
#include "object/sp-item-group.h"
#include "object/sp-path.h"
#include "object/sp-use.h"
#include "object/stroke-measure.h"
#include "style.h"
#include "ui/tools/booleans-builder.h"
#include <functional>

namespace {
using namespace Inkscape;

struct PrintSettingsTest : DocPerCaseTest {
    std::unique_ptr<SPDocument> doc;
    std::unique_ptr<ObjectSet> sel;
    void open(std::string const &body, std::vector<std::string> ids = {"a", "b"})
    {
        sel.reset();
        doc = SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' "
            "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd' xmlns:proof='urn:x-proof:document:1' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='300' height='200'>" + body + "</svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        sel = std::make_unique<ObjectSet>(doc.get());
        for (auto &id : ids) {
            ASSERT_TRUE(doc->getObjectById(id)) << id;
            sel->add(doc->getObjectById(id));
        }
    }
    static std::string get(SPObject *o, char const *key)
    {
        auto v = o->getAttribute(key);
        return v ? v : "-";
    }
    // Overprint, its mode and the even stroke of every painted leaf, in order.
    std::vector<std::string> leaves(SPObject *from = nullptr)
    {
        std::vector<std::string> out;
        auto walk = [&](auto &self, SPObject *o) -> void {
            if (is<SPShape>(o) || is<SPUse>(o)) {
                out.push_back(get(o, "proof:overprint") + "/" + get(o, "proof:overprint-mode") + "/" + get(o, "proof:even-stroke"));
            } else {
                for (auto &c : o->children) self(self, &c);
            }
        };
        if (from) walk(walk, from);
        else for (auto o : sel->items()) walk(walk, o);
        return out;
    }
    void commit(bool flatten)
    {
        BooleanBuilder builder(sel.get(), flatten);
        sel->setList(builder.shape_commit(true, true));
    }
};
using Strings = std::vector<std::string>;

std::string const marks = " proof:overprint='fill stroke' proof:overprint-mode='1' proof:even-stroke='true' ";
std::string const all = "fill stroke/1/true";
std::string const two =
    "<path id='a'" + marks + "d='M10 10H60V60H10Z' style='fill:red;stroke:blue;stroke-width:3'/>"
    "<path id='b'" + marks + "d='M40 20H110V40H40Z' style='fill:lime;stroke:black;stroke-width:3'/>";

TEST_F(PrintSettingsTest, EveryPathCommandKeepsThem)
{
    struct Case { char const *name; std::function<void(ObjectSet &)> run; size_t paths; };
    for (auto const &[name, run, paths] : std::vector<Case>{
             {"union", [](auto &s) { s.pathUnion(true); }, 1},
             {"difference", [](auto &s) { s.pathDiff(true); }, 1},
             {"intersection", [](auto &s) { s.pathIntersect(true); }, 1},
             {"exclusion", [](auto &s) { s.pathSymDiff(true); }, 1},
             {"division", [](auto &s) { s.pathCut(true); }, 2},
             {"cut", [](auto &s) { s.pathSlice(true); }, 2},
             {"combine", [](auto &s) { s.combine(true); }, 1},
             {"break apart", [](auto &s) { s.combine(true); s.breakApart(true); }, 2},
             {"split", [](auto &s) { s.combine(true); s.breakApart(true, false); }, 2},
             {"object to path", [](auto &s) { s.toCurves(true); }, 2},
         }) {
        open(two);
        run(*sel);
        EXPECT_EQ(leaves(), Strings(paths, all)) << name;
    }
    open(two);
    commit(false); // Fracture
    EXPECT_EQ(leaves(), Strings(3, all));
}

TEST_F(PrintSettingsTest, TypeKeepsTheInkOfItsRuns)
{
    for (auto const &[name, run] : std::vector<std::pair<char const *, std::function<void()>>>{
             {"union", [&] { sel->pathUnion(true); }}, {"difference", [&] { sel->pathDiff(true); }},
             {"exclusion", [&] { sel->pathSymDiff(true); }}, {"division", [&] { sel->pathCut(true); }},
             {"cut", [&] { sel->pathSlice(true); }}, {"object to path", [&] { sel->toCurves(true); }},
             {"fracture", [&] { commit(false); }}, {"flatten", [&] { commit(true); }}}) {
        SCOPED_TRACE(name);
        open("<text id='a' x='10' y='60' style='font-family:sans-serif;font-size:50px;fill:#000;stroke:none'>"
             "<tspan style='fill:#c00;stroke:#00c;stroke-width:2'>I</tspan></text>"
             "<path id='b' d='M0 45H30V200H0Z' style='fill:#c00;stroke:#00c;stroke-width:2'/>");
        run();
        doc->ensureUpToDate();
        unsigned seen = 0;
        auto walk = [&](auto &self, SPObject *o) -> void {
            if (is<SPShape>(o)) {
                ++seen;
                if (std::string_view(name) != "cut") EXPECT_EQ(o->style->fill.getColor().toString(), "#cc0000");
                EXPECT_EQ(o->style->stroke.getColor().toString(), "#0000cc");
                EXPECT_NEAR(o->style->stroke_width.computed, 2, 1e-9);
            }
            for (auto &c : o->children) self(self, &c);
        };
        for (auto o : sel->items()) walk(walk, o);
        EXPECT_GT(seen, 0u);
    }
}

TEST_F(PrintSettingsTest, StrokesStayAsWideAsTheyWereShown)
{
    std::string const style = "' style='fill:red;stroke:#000;stroke-width:3'/>";
    std::string const shapes = "<path id='a' d='M10 10H60V60H10Z" + style + "<path id='b' d='M40 20H110V40H40Z" + style;
    std::string const twice = "' transform='scale(2)' style='fill:red;stroke:#000;stroke-width:3'/>";
    std::vector<std::pair<char const *, std::pair<std::string, std::vector<std::string>>>> const scenes = {
        {"own matrix", {"<path id='a' d='M10 10H60V60H10Z" + twice + "<path id='b' d='M40 20H110V40H40Z" + twice, {"a", "b"}}},
        {"parts of a scaled group", {"<g transform='scale(2)'>" + shapes + "</g>", {"a", "b"}}},
        {"scaled group", {"<g id='g' transform='scale(2)'>" + shapes + "</g>", {"g"}}},
        {"stretched clones", {"<defs><path id='o' d='M10 10H60V60H10Z" + style + "</defs>"
            "<use id='a' xlink:href='#o' transform='matrix(2 0 0 1 0 0)' proof:even-stroke='true' proof:stroke-scale='" +
            std::to_string(std::sqrt(2)) + "'/><use id='b' xlink:href='#o' transform='matrix(1 0 0 1 40 5)' "
            "proof:even-stroke='true' proof:stroke-scale='2'/>", {"a", "b"}}}};
    for (auto const &[scene, art] : scenes) {
        for (auto const &[name, run] : std::vector<std::pair<char const *, std::function<void()>>>{
                 {"none", [] {}},
                 {"union", [&] { sel->pathUnion(true); }}, {"difference", [&] { sel->pathDiff(true); }},
                 {"intersection", [&] { sel->pathIntersect(true); }}, {"exclusion", [&] { sel->pathSymDiff(true); }},
                 {"division", [&] { sel->pathCut(true); }}, {"cut", [&] { sel->pathSlice(true); }},
                 {"combine", [&] { sel->combine(true); }},
                 {"combine and break apart", [&] { sel->combine(true); sel->breakApart(true); }},
                 {"object to path", [&] { sel->toCurves(true); }},
                 {"fracture", [&] { commit(false); }}, {"flatten", [&] { commit(true); }}}) {
            SCOPED_TRACE(std::string(scene) + ": " + name);
            open(art.first, art.second);
            run();
            doc->ensureUpToDate();
            unsigned seen = 0;
            for (auto item : sel->items()) {
                measure_strokes(*item, [&](SPItem &, PrintedStroke const &pen) {
                    ++seen;
                    EXPECT_NEAR(pen.major, 6, 1e-4);
                    EXPECT_NEAR(pen.minor, 6, 1e-4);
                });
            }
            EXPECT_GT(seen, 0u);
        }
    }
}

TEST_F(PrintSettingsTest, LiveShapesBecomePaths)
{
    for (std::string shape : {"<rect id='a' width='40' height='30' rx='4'", "<circle id='a' cx='40' cy='40' r='30'",
                              "<path id='a' sodipodi:type='star' sodipodi:sides='5' sodipodi:cx='55' sodipodi:cy='20' "
                              "sodipodi:r1='21' sodipodi:r2='10' sodipodi:arg1='0' sodipodi:arg2='0.6'"}) {
        open(shape + marks + "style='fill:red;stroke:blue'/>", {"a"});
        sel->toCurves(true);
        EXPECT_TRUE(is<SPPath>(sel->single())) << shape;
        EXPECT_EQ(leaves(), Strings{all}) << shape;
    }
    // Nothing is made up where nothing was set.
    open("<rect id='a' width='40' height='30' style='fill:red'/>", {"a"});
    sel->toCurves(true);
    EXPECT_EQ(leaves(), Strings{"-/-/-"});
}

TEST_F(PrintSettingsTest, StrokeToPathSplitsThePair)
{
    std::string const shape = "<path id='a' d='M10 10H60V60H10Z' style='fill:red;stroke:blue;stroke-width:3' proof:overprint";
    // The fill first, then what was the stroke.
    for (auto &[flags, expected] : std::vector<std::pair<std::string, Strings>>{
             {"='fill stroke' proof:overprint-mode='1'", {"fill/1/-", "fill/1/-"}},
             {"='stroke' proof:overprint-mode='0'", {"-/-/-", "fill/0/-"}},
             {"='fill'", {"fill/-/-", "-/-/-"}},
             {"='magic'", {"magic/-/-", "magic/-/-"}}}) {
        open(shape + flags + "/>", {"a"});
        sel->strokesToPaths(false, true);
        EXPECT_EQ(leaves(doc->getObjectById("a")), expected) << flags;
    }
    // Only a stroke: one path, whose fill it is.
    open("<path id='a' d='M10 10H60' proof:overprint='stroke' style='fill:none;stroke:blue;stroke-width:3'/>", {"a"});
    sel->strokesToPaths(false, true);
    EXPECT_EQ(leaves(doc->getObjectById("a")), Strings{"fill/-/-"});
}

TEST_F(PrintSettingsTest, TypeKeepsWhatItsRunsSay)
{
    open("<path id='a' d='M0 0H9V60H0Z'/><text id='b' x='5' y='40' style='font-size:40px;fill:red' proof:overprint='fill'>"
         "<tspan proof:overprint='none'>H</tspan></text>");
    sel->remove(doc->getObjectById("a"));
    sel->toCurves(true);
    EXPECT_EQ(leaves(), Strings{"-/-/-"});
    // One path from type takes the first run's.
    open("<path id='a' d='M0 0H9V60H0Z'/><text id='b' x='5' y='40' style='font-size:40px;fill:red'>"
         "<tspan proof:overprint='fill'>H</tspan></text>", {"b", "a"});
    sel->pathDiff(true, true);
    EXPECT_FALSE(sel->isEmpty());
    open("<text id='b' x='5' y='40' style='font-size:40px;fill:red'><tspan proof:overprint='fill'>H</tspan></text>"
         "<path id='a' d='M0 0H9V60H0Z'/>");
    sel->pathIntersect(true);
    EXPECT_EQ(leaves(), Strings{"fill/-/-"});
}

TEST_F(PrintSettingsTest, UnlinkingACloneKeepsItsOwn)
{
    std::string const source = "<path id='a' d='M10 10H60V60H10Z' style='fill:red;stroke:blue' ";
    for (auto &[original, clone, expected] : std::vector<std::array<std::string, 3>>{
             {"", "proof:overprint='fill' proof:overprint-mode='1'", "fill/1/-"},
             {"proof:overprint='fill stroke'", "proof:overprint-fill='false'", "stroke/-/-"},
             {"proof:overprint='fill'", "proof:overprint='none'", "-/-/-"},
             {"proof:overprint='fill' proof:overprint-mode='0'", "", "fill/0/-"}}) {
        open(source + original + "/><use id='b' xlink:href='#a' x='80' " + clone + "/>", {"b"});
        sel->unlink(true);
        ASSERT_TRUE(is<SPPath>(sel->single()));
        EXPECT_EQ(leaves(), Strings{expected}) << original << " " << clone;
        EXPECT_EQ(get(doc->getObjectById("a"), "proof:overprint"), original.empty() ? "-" :
                  original.find("fill stroke") != original.npos ? "fill stroke" : "fill");
    }
    // A group: every shape in it. A clone in it keeps its link, and the original its setting.
    open("<path id='o' d='M0 0H5V5Z'/><g id='a'><path d='M10 10H60V60H10Z'/><use id='in' xlink:href='#o'/></g>"
         "<use id='b' xlink:href='#a' x='80' proof:overprint='fill'/>", {"b"});
    sel->unlink(true);
    EXPECT_EQ(leaves(), (Strings{"fill/-/-", "fill/-/-"}));
    EXPECT_EQ(leaves(doc->getObjectById("a")), (Strings{"-/-/-", "-/-/-"}));
    EXPECT_EQ(get(doc->getObjectById("o"), "proof:overprint"), "-");
    // Type: a run that had a setting of its own gives way to the clone's.
    open("<text id='a' x='5' y='40' proof:overprint='fill'>A<tspan id='run' proof:overprint='fill'>B</tspan></text>"
         "<use id='b' xlink:href='#a' x='80' proof:overprint='none'/>", {"b"});
    sel->unlink(true);
    auto text = sel->single();
    ASSERT_TRUE(text);
    EXPECT_EQ(get(text, "proof:overprint"), "-");
    EXPECT_EQ(get(text->lastChild(), "proof:overprint"), "-");
    EXPECT_EQ(get(doc->getObjectById("run"), "proof:overprint"), "fill");
}

TEST_F(PrintSettingsTest, ClippedCloneOfAPictureStaysInPlace)
{
    open("<defs><image id='o' width='40' height='30' xlink:href='data:image/png;base64,"
         "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=='/>"
         "<clipPath id='c'><rect x='25' y='12' width='30' height='20'/></clipPath></defs>"
         "<use id='b' xlink:href='#o' x='20' y='10' clip-path='url(#c)' transform='scale(2)' style='opacity:.5'/>"
         "<rect id='a' x='80' y='10' width='60' height='100' fill='red'/>");
    auto image = [&] {
        doc->ensureUpToDate();
        std::vector<Geom::Rect> seen;
        for (auto item : sel->items()) {
            auto use = cast<SPUse>(item);
            if (!use || !use->child) continue;
            EXPECT_NEAR(use->style->opacity.as_double(), .5, 1e-6);
            seen.push_back(*use->child->geometricBounds() * use->get_root_transform() * i2anc_affine(use->parent, nullptr));
        }
        return seen;
    };
    auto before = image();
    ASSERT_EQ(before.size(), 1);
    EXPECT_NEAR(before[0].left(), 40, 1e-6);
    commit(false); // Fracture cuts it in two.
    auto after = image();
    ASSERT_EQ(after.size(), 2);
    for (auto const &box : after) for (int i = 0; i < 4; ++i) EXPECT_LT(Geom::distance(box.corner(i), before[0].corner(i)), 1e-6);
}

TEST_F(PrintSettingsTest, PaintWrittenAsAttributes)
{
    std::string const plain = "<path id='a' d='M10 10H60V60H10Z' fill='red'/>"
        "<path id='b' fill-rule='evenodd' fill='#00ff00' stroke='#000' stroke-width='3' d='M40 20H110V40H40Z M50 24H56V30H50Z'/>";
    open(plain);
    sel->combine(true);
    EXPECT_EQ(get(sel->single(), "fill"), "#00ff00");
    EXPECT_EQ(get(sel->single(), "stroke-width"), "3");
    sel->breakApart(true, false);
    ASSERT_GT(sel->size(), 1);
    for (auto o : sel->items()) {
        EXPECT_EQ(get(o, "fill"), "#00ff00");
        EXPECT_EQ(get(o, "fill-rule"), "evenodd");
        EXPECT_NE(get(o, "d").find('m'), std::string::npos);
    }
    open(plain);
    sel->pathDiff(true);
    EXPECT_EQ(get(sel->single(), "fill"), "red");
}
}
