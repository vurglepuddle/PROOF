// SPDX-License-Identifier: GPL-2.0-or-later
#include "doc-per-case-test.h"
#include "geom-kernel/judge-sets.h"
#include "geom-kernel/serialization.h"
#include "document-undo.h"
#include "object/object-set.h"
#include "object/sp-item-group.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-paint-server.h"
#include "object/sp-path.h"
#include "object/sp-use.h"
#include "object/stroke-measure.h"
#include "path/path-unite.h"
#include "preferences.h"
#include "style.h"
#include "svg/svg.h"
#include "util/numeric/precision.h"
#include "ui/tool/live-corners.h"
#include "xml/repr.h"
#include <2geom/curves.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <map>

namespace {
using namespace Inkscape;
using namespace std::chrono_literals;

std::unique_ptr<SPDocument> make_doc(std::string const &body)
{
    auto xml = R"(<svg width="5200" height="5200" xmlns="http://www.w3.org/2000/svg"
        xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
        xmlns:proof="urn:x-proof:document:1" xmlns:xlink="http://www.w3.org/1999/xlink"
        xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">)" + body + "</svg>";
    auto d = SPDocument::createNewDocFromMem(xml);
    d->ensureUpToDate();
    return d;
}

std::string const back = "<rect id='a' width='40' height='40' fill='red'/>";
std::string const front = "<rect id='b' x='20' width='40' height='40' fill='blue'/>";

struct UniteTest : DocPerCaseTest {
    std::unique_ptr<SPDocument> doc;
    std::unique_ptr<ObjectSet> sel;
    void open(std::string body, std::vector<std::string> ids = {"b", "a"})
    {
        sel.reset();
        doc = make_doc(body);
        sel = std::make_unique<ObjectSet>(doc.get());
        for (auto &id : ids) {
            auto o = doc->getObjectById(id);
            ASSERT_TRUE(o) << id;
            sel->add(o);
        }
    }
    SPPath *result(std::string id = "b", bool legacy = false) {
        auto report = unite_paths(*sel);
        EXPECT_TRUE(report.changed) << report.message << report.detail;
        EXPECT_EQ(report.legacy, legacy) << report.message << report.detail;
        EXPECT_EQ(sel->size(), 1);
        EXPECT_EQ(doc->getObjectById(id), sel->single());
        return cast<SPPath>(sel->single());
    }
    // One path, or the paths of the group that shapes apart become.
    std::vector<SPPath *> pieces() {
        std::vector<SPPath *> out;
        auto item = sel->single();
        if (auto path = cast<SPPath>(item)) return {path};
        if (!is<SPGroup>(item)) return out;
        EXPECT_STREQ(item->getRepr()->name(), "svg:g");
        for (auto &child : item->children) {
            auto path = cast<SPPath>(&child);
            EXPECT_TRUE(path) << child.getId();
            if (path) out.push_back(path);
        }
        EXPECT_GT(out.size(), 1);
        return out;
    }
    std::vector<SPPath *> apart(std::string id = "b", bool legacy = false) {
        auto report = unite_paths(*sel);
        EXPECT_TRUE(report.changed) << report.message << report.detail;
        EXPECT_EQ(report.legacy, legacy) << report.message << report.detail;
        EXPECT_EQ(sel->size(), 1);
        EXPECT_TRUE(is<SPGroup>(sel->single()));
        auto out = pieces();
        // The front shape's own piece stays in front, with its name.
        if (!out.empty()) EXPECT_EQ(out.back(), doc->getObjectById(id));
        return out;
    }
};

TEST_F(UniteTest, FrontStyleStackReferencesUndo)
{
    open(R"(<g inkscape:groupmode='layer' id='low' transform='translate(4 5)'>
            <path id='a' d='M0 0H40V40H0Z' style='fill:red;stroke:purple;opacity:0.3'/></g>
            <g inkscape:groupmode='layer' id='hi' transform='translate(10 5)'>
            <rect id='middle' width='20' height='40'/>
            <rect id='b' inkscape:label='My sign' width='40' height='40' transform='translate(14 0)'
             proof:overprint='fill' proof:even-stroke='true' proof:ink='Custom'
             style='fill:#123456;stroke:#334455;stroke-width:3;opacity:0.7;mix-blend-mode:multiply'/>
            <use id='ref' xlink:href='#b' x='100'/>
            <text id='text'><textPath id='on' xlink:href='#b'>Hello</textPath></text></g>)");
    auto style = std::string(doc->getObjectById("b")->getAttribute("style"));
    auto p = result();
    ASSERT_TRUE(p);
    EXPECT_STREQ(p->label(), "My sign");
    EXPECT_STREQ(p->getAttribute("style"), style.c_str());
    EXPECT_STREQ(p->getAttribute("transform"), "translate(14 0)");
    EXPECT_STREQ(p->getAttribute("proof:overprint"), "fill");
    EXPECT_STREQ(p->getAttribute("proof:even-stroke"), "true");
    EXPECT_STREQ(p->getAttribute("proof:ink"), "Custom");
    EXPECT_EQ(p->parent, doc->getObjectById("hi"));
    EXPECT_EQ(doc->getObjectById("middle")->getNext(), p);
    EXPECT_EQ(p->getNext(), doc->getObjectById("ref"));
    doc->ensureUpToDate();
    EXPECT_NEAR(p->documentGeometricBounds()->width(), 60, 1e-8);
    auto ref = cast<SPUse>(doc->getObjectById("ref"));
    ASSERT_TRUE(ref);
    EXPECT_EQ(ref->trueOriginal(), p);
    EXPECT_STREQ(doc->getObjectById("on")->getAttribute("xlink:href"), "#b");
    auto data = std::string(p->getAttribute("d"));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(doc->getObjectById("a"));
    EXPECT_FALSE(is<SPPath>(doc->getObjectById("b")));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_FALSE(doc->getObjectById("a"));
    EXPECT_STREQ(doc->getObjectById("b")->getAttribute("d"), data.c_str());
}

// Two shapes that share an edge, drawn the opposite way round in the second, as the pieces of a Divide are.
// A handle that is pulled in makes the curve start or stop at a standstill, at either end.
TEST_F(UniteTest, SharedEdgeWithHandlesPulledIn)
{
    struct { char const *there, *back; } const edges[] = {
        {"L100 120", "L100 20"},
        {"C100 20 100 120 100 120", "C100 120 100 20 100 20"},
        {"C100 20 100 90 100 120", "C100 90 100 20 100 20"},
        {"C100 50 100 120 100 120", "C100 120 100 50 100 20"},
        {"C130 50 80 90 100 120", "C80 90 130 50 100 20"},
        {"C100 20 130 90 100 120", "C130 90 100 20 100 20"},
        {"C130 50 100 120 100 120", "C100 120 130 50 100 20"},
        {"C100 20 160 120 100 120", "C160 120 100 20 100 20"},
        {"C100 50 160 120 100 120", "C160 120 100 50 100 20"},
        {"C100 20 40 120 100 120", "C40 120 100 20 100 20"},
        {"C120 50 160 119 100 120", "C160 119 120 50 100 20"},
        {"C120 50 160 110 100 120", "C160 110 120 50 100 20"},
    };
    for (auto &edge : edges) {
        for (bool swapped : {false, true}) {
            SCOPED_TRACE(std::string(edge.there) + (swapped ? " behind" : ""));
            open("<path id='a' d='M100 20" + std::string(edge.there) + "L20 120L20 20Z'/><path id='b' d='M100 120" + edge.back
                 + "L180 20L180 120Z'/>", {"a", "b"});
            if (swapped) {
                auto a = doc->getObjectById("a")->getRepr();
                a->parent()->changeOrder(a, doc->getObjectById("b")->getRepr());
            }
            auto path = result(swapped ? "a" : "b");
            ASSERT_TRUE(path);
            auto box = path->documentGeometricBounds();
            EXPECT_NEAR(box->width(), 160, 1e-6);
            EXPECT_EQ(path->curve()->size(), 1);
            EXPECT_LE(path->curve()->front().size_default(), 6) << path->getAttribute("d");
        }
    }
}

// Optional tab-separated synthetic matrix: label, then paths separated by |.
// A fallback or a no-op is a failed case, even when its geometry looks plausible.
TEST_F(UniteTest, SharedPointProbeFile)
{
    auto name = std::getenv("PROBE_FILE");
    if (!name) GTEST_SKIP();
    std::ifstream in(name);
    ASSERT_TRUE(in.good());
    std::ofstream out(std::string(name) + ".out");
    ASSERT_TRUE(out.good());
    for (std::string line; std::getline(in, line);) {
        auto tab = line.find('\t');
        ASSERT_NE(tab, std::string::npos);
        auto label = line.substr(0, tab);
        SCOPED_TRACE(label);
        std::string body;
        std::vector<std::string> ids;
        std::istringstream rest(line.substr(tab + 1));
        for (std::string d; std::getline(rest, d, '|');) {
            ids.push_back("p" + std::to_string(ids.size()));
            body += "<path id='" + ids.back() + "' d='" + d + "'/>";
        }
        open(body, ids);
        auto start = std::chrono::steady_clock::now();
        auto report = unite_paths(*sel);
        auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        size_t n = 0;
        std::string d;
        EXPECT_TRUE(report.changed && !report.legacy) << report.message << report.detail;
        if (report.changed) for (auto p : pieces()) {
            for (auto &c : *p->curve()) n += c.size_default();
            d += p->getAttribute("d");
            d += '|';
        }
        out << label << '\t' << (!report.changed || report.legacy ? "REFUSED" : "exact") << '\t' << n << '\t' << int(ms) << '\t' << report.detail.substr(0, 400) << '\t' << d << '\n';
    }
}

TEST_F(UniteTest, ContactAndContainment)
{
    for (auto [x, y, count] : {std::tuple{40,0,1}, {40,40,2}, {70,0,2}, {0,0,1}, {10,10,1}}) {
        open(back + "<rect id='b' x='" + std::to_string(x) + "' y='" + std::to_string(y)
             + "' width='40' height='40' fill='none' stroke='green'/>");
        auto paths = count > 1 ? apart() : std::vector{result()};
        ASSERT_EQ(paths.size(), count);
        for (auto p : paths) {
            ASSERT_TRUE(p);
            ASSERT_EQ(p->curve()->size(), 1);
            if (x != 10) EXPECT_EQ((*p->curve())[0].size(), 4);
            EXPECT_TRUE(p->style->fill.isNone());
            EXPECT_FALSE(p->style->stroke.isNone());
        }
    }
    open("<rect id='a' x='10' y='10' width='4' height='4' fill='none'/>" + front);
    EXPECT_EQ(apart().size(), 2);
    open(back + "<rect id='b' x='10' y='10' width='4' height='4' fill='blue'/>");
    ASSERT_TRUE(result());
    EXPECT_EQ(cast<SPPath>(sel->single())->curve()->operator[](0).size(), 4);
    open("<rect id='a' width='40' height='40' fill='none'/>"
         "<rect id='b' x='30' width='30' height='40' fill='none' stroke='black'/>");
    auto p = result();
    ASSERT_TRUE(p);
    EXPECT_NEAR(p->documentGeometricBounds()->width(), 60, 1e-8);
}

TEST_F(UniteTest, ShapesApartBecomeAGroup)
{
    open("<g inkscape:groupmode='layer' id='low'><rect id='a' width='40' height='40' fill='red'/></g>"
         "<g inkscape:groupmode='layer' id='hi' transform='translate(10 5)'><rect id='under' width='9' height='9'/>"
         "<rect id='b' inkscape:label='My sign' inkscape:export-filename='sign.png' width='40' height='40'"
         " transform='translate(60 0)' proof:overprint='fill' class='ink' style='fill:#123456;opacity:0.7'>"
         "<title>Sign</title></rect><use id='ref' xlink:href='#b' x='100'/></g>"
         "<rect id='c' x='200' width='40' height='40'/><rect id='bridge' x='30' y='10' width='60' height='20'/>");
    auto two = apart();
    ASSERT_EQ(two.size(), 2);
    auto group = sel->single();
    EXPECT_EQ(group->parent, doc->getObjectById("hi"));
    EXPECT_EQ(doc->getObjectById("under")->getNext(), group);
    EXPECT_EQ(group->getNext(), doc->getObjectById("ref"));
    EXPECT_FALSE(group->label());
    EXPECT_FALSE(doc->getObjectById("a"));
    for (auto p : two) {
        for (auto key : {"style", "transform", "class", "proof:overprint"})
            EXPECT_STREQ(p->getAttribute(key), two[1]->getAttribute(key)) << key;
        EXPECT_STREQ(p->getAttribute("proof:overprint"), "fill");
    }
    EXPECT_STREQ(two[1]->label(), "My sign");
    EXPECT_FALSE(two[0]->label());
    EXPECT_FALSE(two[0]->getAttribute("inkscape:export-filename"));
    EXPECT_FALSE(two[0]->title());
    ASSERT_TRUE(two[0]->getId());
    EXPECT_STRNE(two[0]->getId(), "b");
    EXPECT_EQ(cast<SPUse>(doc->getObjectById("ref"))->trueOriginal(), two[1]);
    doc->ensureUpToDate();
    EXPECT_NEAR(two[0]->documentGeometricBounds()->left(), 0, 1e-8);
    EXPECT_NEAR(two[1]->documentGeometricBounds()->left(), 70, 1e-8);

    // Again on what it left: the same shapes, and no group in a group.
    auto box = *sel->singleItem()->documentGeometricBounds();
    two = apart();
    ASSERT_EQ(two.size(), 2);
    EXPECT_EQ(sel->single()->parent, doc->getObjectById("hi"));
    EXPECT_STREQ(two[1]->label(), "My sign");
    EXPECT_STREQ(two[1]->getAttribute("proof:overprint"), "fill");
    EXPECT_NEAR(double(two[0]->style->opacity.value)/SP_SCALE24_MAX, .7, 1e-6);
    EXPECT_LT(std::string_view(two[1]->getAttribute("style")).size(), 60) << two[1]->getAttribute("style");
    doc->ensureUpToDate();
    EXPECT_EQ(*sel->singleItem()->documentGeometricBounds(), box);
    EXPECT_EQ(cast<SPUse>(doc->getObjectById("ref"))->trueOriginal(), two[1]);

    // Another shape apart, then the one that joins the first two.
    sel->add(doc->getObjectById("c"));
    EXPECT_EQ(apart("c").size(), 3);
    sel->add(doc->getObjectById("bridge"));
    EXPECT_EQ(apart("bridge").size(), 2);
    for (int i = 0; i < 4; ++i) ASSERT_TRUE(DocumentUndo::undo(doc.get())) << i;
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(doc->getObjectById("a") && doc->getObjectById("c") && doc->getObjectById("bridge"));
    EXPECT_FALSE(is<SPPath>(doc->getObjectById("b")));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_TRUE(is<SPPath>(doc->getObjectById("b")));
    EXPECT_FALSE(doc->getObjectById("a"));
}

TEST_F(UniteTest, PiecesKeepTheirHoles)
{
    // A ring, a shape inside its hole that it doesn't touch, and one outside.
    std::string const ring = "<path id='a' fill-rule='evenodd' d='M0 0H80V80H0Z M10 10H60V60H10Z'/>";
    open(ring + "<rect id='c' x='100' width='20' height='20'/><rect id='b' x='30' y='30' width='9' height='9'/>",
         {"a","b","c"});
    auto check = [&](std::vector<SPPath *> const &paths) {
        ASSERT_EQ(paths.size(), 3);
        std::vector<size_t> contours;
        double area = 0;
        doc->ensureUpToDate();
        for (auto p : paths) {
            contours.push_back(p->curve()->size());
            for (auto &q : *p->curve()) {
                Geom::Point centre;
                double a = 0;
                Geom::centroid(q.toPwSb(), centre, a);
                area += a;
            }
        }
        std::ranges::sort(contours);
        EXPECT_EQ(contours, (std::vector<size_t>{1,1,2}));
        EXPECT_NEAR(std::abs(area), 80*80-50*50+20*20+9*9, 1e-6);
        EXPECT_NEAR(paths.back()->documentGeometricBounds()->width(), 9, 1e-8);
    };
    check(apart());
    // The older method separates them the same way.
    open("<defs><clipPath id='e'><rect width='200' height='200'/></clipPath></defs>" + ring +
         "<rect id='c' x='100' width='20' height='20' clip-path='url(#e)'/>"
         "<rect id='b' x='30' y='30' width='9' height='9'/>", {"a","b","c"});
    check(apart("b", true));
    // One compound path comes apart as well.
    open("<path id='b' d='M0 0H9V9H0Z M20 0H29V9H20Z M40 0H49V9H40Z' sodipodi:nodetypes='cccccssssscczcc'/>", {"b"});
    auto three = apart();
    ASSERT_EQ(three.size(), 3);
    std::vector<std::string> nodes;
    for (auto p : three) nodes.emplace_back(p->getAttribute("sodipodi:nodetypes"));
    std::ranges::sort(nodes);
    EXPECT_EQ(nodes[0], "ccccc");
    EXPECT_EQ(nodes[2], "sssss");
    EXPECT_EQ(nodes[1].size(), 5);
}

TEST_F(UniteTest, NodeMarksStayWithTheirNodes)
{
    auto marks = [&](SPPath *p) { return std::string(p && p->getAttribute("sodipodi:nodetypes") ?
                                                     p->getAttribute("sodipodi:nodetypes") : "none"); };
    // Closed by a line. An unfilled open line contributes no area or marks.
    open("<path id='b' fill='none' stroke='red' d='M0 0H9V9H0Z M50 50H60V70 M20 0H29V9H20Z' "
         "sodipodi:nodetypes='cccccaaaszazs'/>", {"b"});
    auto two = apart();
    ASSERT_EQ(two.size(), 2);
    std::vector<std::string> found{marks(two[0]), marks(two[1])};
    std::ranges::sort(found);
    EXPECT_EQ(found[0], "ccccc");
    // The kernel may start at another node, or go round the other way.
    auto turn = found[1].substr(0, 4);
    EXPECT_EQ(std::ranges::count(turn, 's'), 1) << turn;
    EXPECT_EQ(std::ranges::count(turn, 'z'), 2) << turn;
    EXPECT_EQ(turn[(turn.find('s') + 2) % 4], 'a') << turn;
    EXPECT_EQ(found[1].back(), turn[0]);
    // Its smooth start survives, next to the line that closes it.
    std::string const leaf = "M10 0C20 0 30 10 30 20V40H-10V20C-10 10 0 0 10 0Z";
    open("<rect id='a' x='-20' y='30' width='60' height='20'/><path id='b' d='" + leaf + "' sodipodi:nodetypes='sscccs'/>");
    // Its three curve joints: one is a corner on request, though it looks smooth.
    auto p = result();
    EXPECT_EQ(std::ranges::count(marks(p), 's'), 2 + (marks(p)[0] == 's')) << marks(p);
    // "b" leaves the choice to the editor. Our .ai files say it.
    open("<rect id='a' x='-20' y='30' width='60' height='20'/><path id='b' d='" + leaf + "' sodipodi:nodetypes='zbbcbz'/>");
    p = result();
    EXPECT_EQ(std::ranges::count(marks(p), 's'), 2 + (marks(p)[0] == 's')) << marks(p);
    EXPECT_EQ(std::ranges::count(marks(p), 'z'), 1 + (marks(p)[0] == 'z')) << marks(p);
    // Only one of them has marks. The other's joints are guessed, not made corners.
    open("<path id='a' d='" + leaf + "'/><path id='b' d='M20 30H50V50H20Z' sodipodi:nodetypes='ccccc'/>");
    p = result();
    EXPECT_EQ(std::ranges::count(marks(p), 's'), 3 + (marks(p)[0] == 's')) << marks(p);
    EXPECT_EQ(marks(p).size(), (*p->curve())[0].size() + 1);
    // The node tool counts more nodes than an arc has ends.
    open("<circle id='a' r='20'/><path id='b' d='M10 -5H50V5H10Z' sodipodi:nodetypes='ccccc'/>");
    EXPECT_EQ(marks(result()), "none");
    open(back + front);
    EXPECT_EQ(marks(result()), "none");
}

TEST_F(UniteTest, HoleAndOpen)
{
    open("<path id='a' fill-rule='evenodd' d='M0 0H80V80H0Z M10 10H20V20H10Z'/>"
         "<path id='b' d='M70 0 L100 30 L70 60'/>");
    auto p = result();
    ASSERT_TRUE(p);
    EXPECT_EQ(p->curve()->size(), 2);
    EXPECT_NEAR(p->documentGeometricBounds()->width(), 100, 1e-8);
    open(back + "<path id='b' d='M100 50L130 70' fill='none' stroke='black'/>");
    p = result();
    ASSERT_TRUE(p);
    EXPECT_TRUE(p->style->fill.isNone());
    EXPECT_NEAR(p->documentGeometricBounds()->width(), 40, 1e-8);
}

TEST_F(UniteTest, ArcsAndLiveGeometry)
{
    open("<circle id='a' cx='60' cy='60' r='50'/><circle id='b' cx='120' cy='60' r='50'/>");
    auto p = result();
    ASSERT_TRUE(p);
    ASSERT_EQ(p->curve()->size(), 1);
    EXPECT_EQ((*p->curve())[0].size(), 8) << p->getAttribute("d");
    for (auto &c : (*p->curve())[0]) EXPECT_TRUE(dynamic_cast<Geom::EllipticalArc const *>(&c));
    // Equal page points can have different local coordinates.
    open("<circle id='a' r='50'/><circle id='b' r='50' transform='translate(100 0)'/>");
    EXPECT_EQ(apart().size(), 2);
    open(back + "<rect id='b' x='30' rx='6' width='50' height='40'/>");
    p = result();
    ASSERT_TRUE(p);
    EXPECT_GT((*p->curve())[0].size(), 4);
    auto corners = UI::LiveCorners::Model::fromPath(sp_svg_read_pathv("M30 0H80V40H30Z"));
    corners.corners = {{0, 1, 6}};
    open(back + "<path id='b' inkscape:live-corners='" + corners.write() + "' d='" +
         sp_svg_write_path(corners.render()) + "'/>");
    p = result();
    ASSERT_TRUE(p);
    EXPECT_FALSE(p->getAttribute("inkscape:live-corners"));
    EXPECT_GT((*p->curve())[0].size(), 4);
    open(back + "<path id='b' sodipodi:type='star' sodipodi:sides='5' sodipodi:cx='55' sodipodi:cy='20' "
                "sodipodi:r1='21' sodipodi:r2='10' sodipodi:arg1='0' sodipodi:arg2='0.62831853'/>");
    p = result();
    ASSERT_TRUE(p);
    EXPECT_FALSE(p->getAttribute("sodipodi:type"));
    EXPECT_GT((*p->curve())[0].size(), 6);
}

TEST_F(UniteTest, EffectUsesVisibleOutline)
{
    open("<defs><inkscape:path-effect id='pe' effect='bool_op' operation='diff' operand-path='#cut' "
         "lpeversion='1' hide-linked='true'/></defs><path id='cut' d='M50 10H60V20H50Z'/>" + back +
         "<path id='b' inkscape:path-effect='#pe' inkscape:original-d='M30 0H80V40H30Z' d='M30 0H80V40H30Z'/>");
    auto item = cast<SPPath>(doc->getObjectById("b"));
    ASSERT_TRUE(item && item->hasPathEffect());
    item->update_patheffect(true);
    ASSERT_EQ(item->curve()->size(), 2);
    auto p = result();
    ASSERT_TRUE(p);
    EXPECT_EQ(p->curve()->size(), 2);
    EXPECT_FALSE(p->getAttribute("inkscape:path-effect"));
    EXPECT_FALSE(p->getAttribute("inkscape:original-d"));
}

TEST_F(UniteTest, NestedGroupAndPaint)
{
    open(back + "<g id='b' fill='blue' transform='translate(20 0)'><g transform='scale(2)'>"
                "<rect width='5' height='5'/><rect id='leaf' width='20' height='20'/></g></g>");
    auto p = result("leaf");
    ASSERT_TRUE(p);
    EXPECT_FALSE(doc->getObjectById("b"));
    EXPECT_NEAR(p->documentGeometricBounds()->width(), 60, 1e-8);
    EXPECT_EQ(p->i2doc_affine(), Geom::Affine(2,0,0,2,20,0));
    EXPECT_FALSE(p->style->fill.isNone());
    for (auto kind : {"linearGradient", "pattern"}) {
        for (auto units : {"userSpaceOnUse", "objectBoundingBox"}) {
            auto attr = std::string(kind) == "pattern" ? "patternUnits" : "gradientUnits";
            auto def = std::string("<defs><") + kind + " id='paint' width='1' height='1' " + attr + "='" + units + "'/></defs>";
            open(def + back + "<rect id='b' transform='translate(20)' width='40' height='40' fill='url(#paint)'/>");
            p = result();
            ASSERT_TRUE(p);
            EXPECT_STREQ(p->getAttribute("fill"), "url(#paint)");
            EXPECT_STREQ(doc->getObjectById("paint")->getAttribute(attr), units);
            EXPECT_STREQ(p->getAttribute("transform"), "translate(20)");
        }
    }
}

TEST_F(UniteTest, SingleTextRunAndDirectClone)
{
    open("<rect id='a' width='3' height='5'/><text id='b' x='25' y='20' style='font-size:20px;fill:green'>Ink</text>");
    EXPECT_EQ(apart().size(), 4);
    // PROOF's own type has a run for each line, and more where the size or the font changes.
    open("<rect id='a' width='3' height='5'/><text id='b' x='25' y='20' style='font-size:20px;fill:green'><tspan "
         "sodipodi:role='line' x='25' y='20' style='fill:blue'>I<tspan style='font-size:30px'>n</tspan>k</tspan>\n"
         "<tspan sodipodi:role='line' x='25' y='50' style='fill:blue'>l</tspan></text>");
    auto letters = apart();
    EXPECT_EQ(letters.size(), 5);
    EXPECT_NE(std::string(letters.back()->getAttribute("style")).find("fill:blue"), std::string::npos);
    // Out of a plain group, without a transform to no effect.
    open(back + "<g id='g'><rect id='b' x='20' width='40' height='40' fill='blue'/></g>", {"a","g"});
    ASSERT_TRUE(result());
    EXPECT_FALSE(sel->single()->getAttribute("transform"));
    EXPECT_STREQ(sel->single()->getAttribute("style"), "fill:blue");
    // Process and spot inks come through as they were, however often it runs.
    std::string const inks = "fill:device-cmyk(0.1 0.2 0.3 0.4);stroke:url(#ink);stroke-width:2";
    open("<defs><linearGradient id='ink' inkscape:swatch='solid' proof:ink='Signal' "
         "proof:ink-alternate='device-cmyk(0 1 1 0)'><stop style='stop-color:device-cmyk(0 1 1 0)'/></linearGradient></defs>" +
         back + "<g id='g'><rect id='b' x='90' width='40' height='40' proof:overprint='both' style='" + inks + "'/></g>", {"a","g"});
    for (int i = 0; i < 3; ++i) {
        for (auto p : apart()) {
            EXPECT_EQ(p->getAttribute("style"), inks) << i;
            EXPECT_STREQ(p->getAttribute("proof:overprint"), "both");
        }
    }
    open(back + "<use id='b' xlink:href='#a' x='20' opacity='.5'/>");
    auto p = result();
    ASSERT_TRUE(p);
    EXPECT_NEAR(p->documentGeometricBounds()->width(), 60, 1e-8);
    EXPECT_NEAR(double(p->style->opacity.value)/SP_SCALE24_MAX, .5, 1e-6);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(is<SPUse>(doc->getObjectById("b")));
    open(back + "<use id='c' xlink:href='#a' x='20'/>" + front, {"b","a","c"});
    ASSERT_TRUE(result());
    EXPECT_FALSE(doc->getObjectById("c"));
    EXPECT_FALSE(doc->getObjectById("a"));
}

TEST_F(UniteTest, StrokeOfAStretchedClone)
{
    // The clone's stroke is even, and 1.5 times as wide as its frame would make it.
    auto const source = back.substr(0, back.find("/>")) + " style='stroke:#000;stroke-width:4;stroke-dasharray:6,2'/>";
    for (auto place : {"translate(20 5)", "matrix(4 0 0 1 20 0)", "matrix(2 .5 0 1 20 0)"}) {
        SCOPED_TRACE(place);
        open(source + "<use id='b' xlink:href='#a' transform='" + place +
             "' proof:even-stroke='true' proof:stroke-scale='1.5'/>");
        auto clone = cast<SPItem>(doc->getObjectById("b"));
        double width = 0;
        measure_strokes(*clone, [&](SPItem &, PrintedStroke const &pen) { width = pen.major; });
        EXPECT_NEAR(width, 6 * clone->transform.descrim(), 1e-5);
        auto p = result();
        ASSERT_TRUE(p);
        EXPECT_FALSE(p->getAttribute("proof:stroke-scale"));
        EXPECT_STREQ(p->getAttribute("proof:even-stroke"), "true");
        unsigned seen = 0;
        measure_strokes(*p, [&](SPItem &, PrintedStroke const &pen) {
            ++seen;
            EXPECT_FALSE(pen.uneven());
            EXPECT_NEAR(pen.major, width, 1e-5);
        });
        EXPECT_EQ(seen, 1u);
        ASSERT_EQ(p->style->stroke_dasharray.values.size(), 2u);
        EXPECT_NEAR(p->style->stroke_dasharray.values[0].computed, 9, 1e-9);
    }
}

TEST_F(UniteTest, OverprintOfClonesAndType)
{
    auto overprint = [&](std::string const &body) {
        open(body);
        auto r = unite_paths(*sel);
        EXPECT_TRUE(r.changed) << r.message;
        std::string out;
        for (auto p : pieces()) {
            for (auto key : {"proof:overprint", "proof:overprint-mode"})
                out += std::string(p->getAttribute(key) ? p->getAttribute(key) : "-") + " ";
            EXPECT_FALSE(p->getAttribute("proof:overprint-fill"));
        }
        return out;
    };
    std::string const source = "<rect id='a' width='40' height='40' fill='red' ";
    EXPECT_EQ(overprint(source + "/><use id='b' xlink:href='#a' x='20' proof:overprint='fill' proof:overprint-mode='1'/>"), "fill 1 ");
    EXPECT_EQ(overprint(source + "/><use id='b' xlink:href='#a' x='90' proof:overprint-fill='true'/>"), "fill - fill - ");
    EXPECT_EQ(overprint(source + "proof:overprint='fill'/><use id='b' xlink:href='#a' x='20' proof:overprint='none'/>"), "- - ");
    EXPECT_EQ(overprint(source + "/><text id='b' x='5' y='30' style='font-size:30px;fill:#00f'>"
                                 "<tspan sodipodi:role='line' proof:overprint='fill'>I</tspan></text>"), "fill - ");
    // Our .ai files have the ink of type on its run.
    for (std::string clone : {"", "<use id='c' xlink:href='#b' x='3'/>"}) {
        open(source + "/><text id='b' x='5' y='30' transform='translate(4 0)' style='font-size:30px;opacity:0.5'>"
                      "<tspan style='fill:device-cmyk(0 1 1 0)'>I</tspan></text>" + clone,
             {"a", clone.empty() ? "b" : "c"});
        ASSERT_TRUE(unite_paths(*sel).changed);
        auto p = pieces().back();
        EXPECT_NE(std::string(p->getAttribute("style")).find("fill:device-cmyk(0 1 1 0)"), std::string::npos) << p->getAttribute("style");
        EXPECT_NEAR(double(p->style->opacity.value)/SP_SCALE24_MAX, .5, 1e-6);
        if (clone.empty()) EXPECT_STREQ(p->getAttribute("transform"), "translate(4 0)");
    }
    // Things behind the front don't pass theirs on.
    EXPECT_EQ(overprint(source + "proof:overprint='fill'/>" + front), "- - ");
}

TEST_F(UniteTest, NamedFallbacks)
{
    auto check = [&](std::string const &why, std::chrono::milliseconds deadline = 4000ms) {
        auto r = unite_paths(*sel, deadline);
        ASSERT_TRUE(r.changed) << r.message << r.detail;
        EXPECT_TRUE(r.legacy);
        EXPECT_NE(r.message.find("older method"), std::string::npos);
        EXPECT_NE(r.message.find(why), std::string::npos) << r.message;
        ASSERT_FALSE(pieces().empty());
        EXPECT_EQ(doc->getObjectById("b"), pieces().back());
    };
    open(back + front);
    check("four seconds", 0ms);
    open(back + "<text id='b' x='25' y='20' style='font-size:20px;fill:green'><tspan>I<tspan style='fill:red'>n</tspan>k</tspan></text>");
    check("more than one colour");
    open("<defs><rect id='source' width='40' height='40' fill='blue'/><use id='original' xlink:href='#source'/></defs>" + back +
         "<use id='b' xlink:href='#original' x='20'/>");
    check("clone");
    open(back + "<g id='g' opacity='.4'>" + front + "</g>", {"a","g"});
    check("group opacity");
    EXPECT_EQ(sel->single()->parent, doc->getObjectById("g"));
    open(back + "<g id='g' style='mix-blend-mode:multiply'>" + front + "</g>", {"a","g"});
    check("group blend mode");
    open(back + "<g id='g' style='isolation:isolate'>" + front + "</g>", {"a","g"});
    check("isolates");
    for (auto [element, attr] : {std::pair{"clipPath","clip-path"}, {"mask","mask"}, {"filter","filter"}}) {
        auto body = std::string("<defs><") + element + " id='e'><rect width='200' height='200'/></" + element + "></defs>";
        open(body + back + "<rect id='b' inkscape:label='Badge' width='90' height='70' " + attr + "='url(#e)'/>");
        check("Badge");
        EXPECT_STREQ(sel->single()->getAttribute(attr), "url(#e)");
    }
    open("<rect id='a' width='40' height='40' transform='translate(1100000,0)'/>" + front);
    check("outside the range");
    open(back + "<rect id='b' width='10' height='10' transform='scale(0.0000001,1)'/>");
    check("uneven stretch");
}

TEST_F(UniteTest, RefusalPreservesDocumentSelectionAndHistory)
{
    for (auto bad : {"<g id='b'><rect width='20' height='20'/><image width='20' height='20'/></g>",
                     "<use id='b' xlink:href='#missing'/>",
                     "<rect id='b' width='4' height='4' transform='scale(0)'/>"}) {
        open(back + bad);
        auto before = sp_repr_save_buf(doc->getReprDoc());
        auto selected = sel->items_vector();
        auto r = unite_paths(*sel);
        EXPECT_FALSE(r.changed);
        EXPECT_FALSE(r.message.empty());
        EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_EQ(selected, sel->items_vector());
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
}

// Difference and Intersection. "covers" is asked in page coordinates.
struct CommandTest : UniteTest {
    PathCommand command = PathCommand::MinusFront;
    UniteReport run(std::chrono::milliseconds deadline = 4000ms) {
        auto report = combine_paths(*sel, command, deadline);
        doc->ensureUpToDate();
        return report;
    }
    std::vector<SPPath *> made(std::string id, size_t count = 1, bool legacy = false) {
        auto report = run();
        EXPECT_TRUE(report.changed) << report.message << report.detail;
        EXPECT_EQ(report.legacy, legacy) << report.message << report.detail;
        EXPECT_EQ(sel->size(), 1);
        auto out = pieces();
        EXPECT_EQ(out.size(), count);
        EXPECT_FALSE(out.empty());
        if (!out.empty()) EXPECT_EQ(out.back(), doc->getObjectById(id));
        return out;
    }
    bool covers(Geom::Point p) {
        for (auto path : pieces()) if ((*path->curve() * path->i2doc_affine()).winding(p)) return true;
        return false;
    }
    void refuses(std::string const &why) {
        auto before = sp_repr_save_buf(doc->getReprDoc());
        auto selected = sel->items_vector();
        auto r = run();
        EXPECT_FALSE(r.changed);
        EXPECT_FALSE(r.legacy);
        EXPECT_NE(r.message.find(why), std::string::npos) << r.message;
        EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
        EXPECT_EQ(selected, sel->items_vector());
        EXPECT_FALSE(DocumentUndo::undo(doc.get()));
    }
};

TEST_F(CommandTest, DifferenceKeepsTheBackShape)
{
    // As measured in Illustrator: the back one's paint, stroke, opacity and place, less all in front.
    open(R"(<g inkscape:groupmode='layer' id='low' transform='translate(4 5)'><rect id='under' width='9' height='9'/>
            <rect id='a' inkscape:label='My sign' width='60' height='40' transform='translate(2 0)'
             proof:overprint='fill' style='fill:#123456;stroke:#334455;stroke-width:3;opacity:0.7;mix-blend-mode:multiply'/>
            <rect id='between' width='20' height='40'/><use id='ref' xlink:href='#a' x='100'/>
            <rect id='c' x='-3' y='-10' width='15' height='30' style='opacity:.2;fill:lime'/></g>
            <g inkscape:groupmode='layer' id='hi'><rect id='b' x='56' width='40' height='90' fill='blue'/></g>)", {"b", "a", "c"});
    auto style = std::string(doc->getObjectById("a")->getAttribute("style"));
    auto p = made("a").back();
    ASSERT_TRUE(p);
    EXPECT_STREQ(p->label(), "My sign");
    EXPECT_STREQ(p->getAttribute("style"), style.c_str());
    EXPECT_STREQ(p->getAttribute("transform"), "translate(2 0)");
    EXPECT_STREQ(p->getAttribute("proof:overprint"), "fill");
    EXPECT_EQ(doc->getObjectById("under")->getNext(), p);
    EXPECT_EQ(p->getNext(), doc->getObjectById("between"));
    EXPECT_FALSE(doc->getObjectById("b") || doc->getObjectById("c"));
    EXPECT_EQ(cast<SPUse>(doc->getObjectById("ref"))->trueOriginal(), p);
    EXPECT_EQ(p->curve()->size(), 1);
    EXPECT_EQ((*p->curve())[0].size(), 6);
    EXPECT_FALSE(covers({10, 10}));
    EXPECT_TRUE(covers({10, 40}));
    EXPECT_TRUE(covers({50, 10}));
    EXPECT_FALSE(covers({60, 40}));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(doc->getObjectById("b") && doc->getObjectById("c"));
    EXPECT_FALSE(is<SPPath>(doc->getObjectById("a")));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_FALSE(doc->getObjectById("b"));
}

TEST_F(CommandTest, DifferenceContactAndContainment)
{
    auto cut = [&](std::string const &shape) { open(back + "<rect id='b' fill='blue' " + shape + "/>"); };
    // Apart, along an edge, at a corner: the back one stays as it was and the front one goes.
    for (auto at : {"x='70'", "x='40'", "x='40' y='40'"}) {
        cut(std::string("width='40' height='40' ") + at);
        auto p = made("a").back();
        EXPECT_EQ((*p->curve())[0].size(), 4) << at;
        EXPECT_NEAR(p->documentGeometricBounds()->area(), 1600, 1e-6);
        EXPECT_FALSE(doc->getObjectById("b"));
    }
    cut("x='10' y='10' width='4' height='4'");
    EXPECT_EQ(made("a").back()->curve()->size(), 2);
    EXPECT_FALSE(covers({12, 12}));
    EXPECT_TRUE(covers({20, 12}));
    // Cut in two: a group, and the larger part keeps the name.
    cut("x='10' y='-5' width='4' height='60'");
    auto two = made("a", 2);
    EXPECT_NEAR(two[0]->documentGeometricBounds()->width(), 10, 1e-6);
    EXPECT_NEAR(two[1]->documentGeometricBounds()->width(), 26, 1e-6);
    EXPECT_STREQ(two[0]->getAttribute("fill"), "red");
    for (auto all : {"width='40' height='40'", "x='-1' y='-1' width='50' height='50'"}) {
        cut(all);
        refuses("covered completely");
    }
}

TEST_F(CommandTest, DifferenceOpenLinesAndPaint)
{
    // A line in front takes nothing away and goes. At the back there is nothing to cut.
    open(back + "<path id='b' d='M-5 20H60' fill='none' stroke='black'/>");
    EXPECT_EQ((*made("a").back()->curve())[0].size(), 4);
    EXPECT_FALSE(doc->getObjectById("b"));
    open("<path id='a' d='M-5 20H60' fill='none' stroke='black'/>" + front);
    refuses("encloses no area");
    open("<rect id='a' width='40' height='40' fill='none' stroke='green'/>" + front);
    EXPECT_TRUE(made("a").back()->style->fill.isNone());
    open(back, {"a"});
    refuses("at least two");
    // What only cuts can look any way it likes, unless that changes its shape.
    for (auto look : {"opacity='.4'", "style='mix-blend-mode:multiply'", "style='isolation:isolate'", "filter='url(#e)'"}) {
        open("<defs><filter id='e'><feGaussianBlur stdDeviation='2'/></filter></defs>" + back + "<g id='g' " + look + ">" + front + "</g>", {"a", "g"});
        made("a");
        EXPECT_FALSE(covers({30, 20})) << look;
        EXPECT_FALSE(doc->getObjectById("g"));
    }
    open("<defs><clipPath id='e'><rect width='200' height='200'/></clipPath></defs>" + back + "<g id='g' clip-path='url(#e)'>" + front + "</g>", {"a", "g"});
    made("a", 1, true);
}

TEST_F(CommandTest, DifferenceTakesGroupsApart)
{
    // In Illustrator the shape furthest back is the one that is cut, also by others of its own group.
    std::string group = "<g id='g' transform='translate(5 0)' fill='red'><rect id='a' width='40' height='40'/>"
                        "<rect id='in' x='20' y='20' width='40' height='40'/></g>";
    open("<rect id='under' width='3' height='3'/>" + group + "<rect id='b' x='-3' width='18' height='10'/>", {"b", "g"});
    auto p = made("a").back();
    EXPECT_FALSE(doc->getObjectById("g") || doc->getObjectById("in"));
    EXPECT_EQ(doc->getObjectById("under")->getNext(), p);
    EXPECT_FALSE(covers({30, 30}));
    EXPECT_FALSE(covers({10, 5}));
    EXPECT_TRUE(covers({10, 20}));
    EXPECT_TRUE(covers({40, 10}));
    EXPECT_FALSE(p->style->fill.isNone());
    // One group on its own has all it needs.
    open(group, {"g"});
    made("a");
    EXPECT_FALSE(covers({30, 30}));
}

TEST_F(CommandTest, DifferenceWithTypeAndClones)
{
    open("<rect id='a' width='80' height='60' fill='red'/>"
         "<text id='b' x='10' y='50' style='font-size:50px;font-family:Arial;font-weight:bold'>I</text>");
    auto box = *cast<SPItem>(doc->getObjectById("b"))->documentGeometricBounds();
    auto p = made("a").back();
    EXPECT_EQ(p->curve()->size(), 2);
    EXPECT_FALSE(covers(box.midpoint()));
    EXPECT_TRUE(covers({70, 5}));
    // Letters that only cut can have any colours.
    open("<rect id='a' width='80' height='60' fill='red'/><text id='b' x='10' y='50' style='font-size:50px;font-family:Arial'>"
         "<tspan style='fill:lime'>I</tspan><tspan style='fill:blue'>I</tspan></text>");
    EXPECT_EQ(made("a").back()->curve()->size(), 3);
    // Clones on either side. What they show is used, and their original stays.
    std::string const source = "<defs><rect id='source' width='40' height='40' style='fill:lime;stroke:red'/></defs>";
    open(source + "<use id='a' xlink:href='#source' x='5'/>" + "<use id='b' xlink:href='#source' transform='translate(20 20)'/>");
    p = made("a").back();
    EXPECT_TRUE(doc->getObjectById("source"));
    EXPECT_NE(std::string(p->getAttribute("style")).find("fill:lime"), std::string::npos) << p->getAttribute("style");
    EXPECT_NEAR(p->documentGeometricBounds()->left(), 5, 1e-8);
    EXPECT_FALSE(covers({30, 30}));
    EXPECT_TRUE(covers({30, 10}));
}

TEST_F(CommandTest, MinusBackCutsTheFrontShape)
{
    command = PathCommand::MinusBack;
    // The mirror of Difference: the front one's paint and place, less all behind it.
    open(R"(<g inkscape:groupmode='layer' id='low'><rect id='a' width='60' height='40' fill='red'/>
            <rect id='c' x='90' width='20' height='90' style='opacity:.2;fill:lime'/><rect id='between' width='20' height='40'/></g>
            <g inkscape:groupmode='layer' id='hi' transform='translate(4 5)'><rect id='under' width='9' height='9'/>
            <rect id='b' inkscape:label='My sign' x='36' width='60' height='90' transform='translate(2 0)' proof:overprint='fill'
             style='fill:#123456;stroke:#334455;stroke-width:3;opacity:0.7'/><rect id='above' width='5' height='5'/></g>)", {"b", "a", "c"});
    auto style = std::string(doc->getObjectById("b")->getAttribute("style"));
    auto p = made("b").back();
    ASSERT_TRUE(p);
    EXPECT_STREQ(p->label(), "My sign");
    EXPECT_STREQ(p->getAttribute("style"), style.c_str());
    EXPECT_STREQ(p->getAttribute("transform"), "translate(2 0)");
    EXPECT_STREQ(p->getAttribute("proof:overprint"), "fill");
    EXPECT_EQ(doc->getObjectById("under")->getNext(), p);
    EXPECT_EQ(p->getNext(), doc->getObjectById("above"));
    EXPECT_TRUE(doc->getObjectById("between"));
    EXPECT_FALSE(doc->getObjectById("a") || doc->getObjectById("c"));
    EXPECT_FALSE(covers({50, 20}));
    EXPECT_FALSE(covers({95, 50}));
    EXPECT_TRUE(covers({70, 20}));
    EXPECT_TRUE(covers({50, 60}));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(doc->getObjectById("a") && doc->getObjectById("c"));
    EXPECT_FALSE(is<SPPath>(doc->getObjectById("b")));
}

TEST_F(CommandTest, MinusBackEdges)
{
    command = PathCommand::MinusBack;
    // Apart or side by side: the front one stays as it was and the back one goes.
    for (auto at : {"x='70'", "x='40'", "x='40' y='40'"}) {
        open(back + "<rect id='b' width='40' height='40' fill='blue' " + at + "/>");
        auto p = made("b").back();
        EXPECT_EQ((*p->curve())[0].size(), 4) << at;
        EXPECT_FALSE(doc->getObjectById("a"));
    }
    // Cut in two: a group, and the larger part keeps the name.
    open("<rect id='a' x='10' y='-5' width='4' height='60'/><rect id='b' width='40' height='40' fill='blue'/>");
    auto two = made("b", 2);
    EXPECT_NEAR(two[1]->documentGeometricBounds()->width(), 26, 1e-6);
    open("<rect id='a' x='-1' y='-1' width='50' height='50'/><rect id='b' width='40' height='40'/>");
    refuses("covered completely");
    // A line behind takes nothing away. In front there is nothing to cut.
    open("<path id='a' d='M-5 20H60' fill='none' stroke='black'/><rect id='b' width='40' height='40' fill='blue'/>");
    EXPECT_EQ((*made("b").back()->curve())[0].size(), 4);
    EXPECT_FALSE(doc->getObjectById("a"));
    open(back + "<path id='b' d='M-5 20H60' fill='none' stroke='black'/>");
    refuses("in front and encloses no area");
    open(back, {"a"});
    refuses("at least two");
    // Groups are taken apart. The shape furthest in front is cut, also by others of its own group.
    std::string const group = "<g id='g' style='fill:lime'><rect id='in' width='40' height='40'/><g><rect id='b' x='20' y='20' width='40' height='40'/></g></g>";
    open("<rect id='a' x='50' width='30' height='90'/>" + group, {"a", "g"});
    auto p = made("b").back();
    EXPECT_FALSE(doc->getObjectById("g") || doc->getObjectById("in"));
    EXPECT_FALSE(covers({30, 30}));
    EXPECT_FALSE(covers({55, 50}));
    EXPECT_TRUE(covers({30, 50}));
    EXPECT_NE(std::string(p->getAttribute("style")).find("fill:lime"), std::string::npos);
    // What only cuts can look any way it likes. The shape that is cut can't.
    for (bool behind : {true, false}) {
        auto one = std::string("<g id='g' style='opacity:.4'>") + (behind ? back : front) + "</g>";
        open(behind ? one + front : back + one, behind ? std::vector<std::string>{"g", "b"} : std::vector<std::string>{"a", "g"});
        made("b", 1, !behind);
        EXPECT_FALSE(covers({30, 20}));
        EXPECT_TRUE(covers({50, 20}));
    }
}

TEST_F(CommandTest, IntersectionIsWhatAllShare)
{
    command = PathCommand::Intersect;
    open("<rect id='a' width='60' height='60' fill='red'/><rect id='middle' width='5' height='5'/>"
         "<rect id='c' x='20' width='60' height='60' fill='lime'/><rect id='above' width='5' height='5'/>"
         "<rect id='b' x='40' y='30' width='60' height='60' style='fill:blue;stroke:red;opacity:.6;mix-blend-mode:multiply'/>",
         {"c", "b", "a"});
    auto style = std::string(doc->getObjectById("b")->getAttribute("style"));
    auto p = made("b").back();
    EXPECT_STREQ(p->getAttribute("style"), style.c_str());
    EXPECT_EQ(doc->getObjectById("above")->getNext(), p);
    EXPECT_FALSE(doc->getObjectById("a") || doc->getObjectById("c"));
    EXPECT_EQ(*p->documentGeometricBounds(), Geom::Rect::from_xywh(40, 30, 20, 30));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(doc->getObjectById("a") && doc->getObjectById("c"));

    // Two of three overlap, but nothing is common to all. So do an edge and a corner.
    open("<rect id='a' width='60' height='60'/><rect id='c' x='20' width='60' height='60'/><rect id='b' x='70' width='9' height='9'/>",
         {"a", "b", "c"});
    refuses("no area that all");
    for (auto at : {"x='70'", "x='40'", "x='40' y='40'"}) {
        open(back + "<rect id='b' width='40' height='40' " + at + "/>");
        refuses("no area that all");
    }
    open(back + "<path id='b' d='M-5 20H60' fill='none' stroke='black'/>");
    refuses("encloses no area");
    // Two areas in common: a group, the larger one last.
    open("<path id='a' d='M0 0H90V40H60V10H20V40H0Z'/><rect id='b' x='-5' y='20' width='200' height='10' fill='blue'/>");
    auto two = made("b", 2);
    EXPECT_NEAR(two[0]->documentGeometricBounds()->width(), 20, 1e-6);
    EXPECT_NEAR(two[1]->documentGeometricBounds()->width(), 30, 1e-6);
    // Alike, one on the other.
    open(back + "<rect id='b' width='40' height='40' fill='blue'/>");
    EXPECT_EQ((*made("b").back()->curve())[0].size(), 4);
}

TEST_F(CommandTest, ExclusionLeavesOutWhatIsCoveredTwice)
{
    command = PathCommand::Exclude;
    open(back + "<rect id='b' x='20' y='20' width='40' height='40' style='fill:blue;opacity:.5' proof:overprint='fill'/>");
    auto two = made("b", 2);
    EXPECT_FALSE(covers({30, 30}));
    EXPECT_TRUE(covers({10, 10}));
    EXPECT_TRUE(covers({50, 50}));
    for (auto p : two) {
        EXPECT_NE(std::string(p->getAttribute("style")).find("fill:blue"), std::string::npos);
        EXPECT_STREQ(p->getAttribute("proof:overprint"), "fill");
        EXPECT_EQ((*p->curve())[0].size(), 6);
    }
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_TRUE(doc->getObjectById("a"));
    // One inside the other makes a hole. Three on top of each other are there again.
    open(back + "<rect id='b' x='10' y='10' width='20' height='20' fill='blue'/>");
    EXPECT_EQ(made("b").back()->curve()->size(), 2);
    EXPECT_FALSE(covers({20, 20}));
    open(back + "<rect id='c' x='10' y='10' width='20' height='20'/><rect id='b' x='10' y='10' width='20' height='20' fill='blue'/>", {"a", "b", "c"});
    EXPECT_EQ(made("b").back()->curve()->size(), 1);
    EXPECT_TRUE(covers({20, 20}));
    open(back + "<rect id='b' x='40' width='40' height='40' fill='blue'/>");
    EXPECT_EQ((*made("b").back()->curve())[0].size(), 4);
    open(back + "<path id='b' d='M-5 20H60' style='fill:none;stroke:black'/>");
    EXPECT_TRUE(made("b").back()->style->fill.isNone());
    open(back + "<rect id='b' width='40' height='40' fill='blue'/>");
    refuses("cover each other");
}

TEST_F(CommandTest, OlderMethodGivesTheSameShapes)
{
    std::string const body = "<circle id='a' cx='50' cy='50' r='40' fill='red'/><rect id='c' x='40' y='-5' width='20' height='120'/>"
                             "<rect id='b' x='30' y='30' width='80' height='15' fill='blue'/>";
    for (auto which : {PathCommand::MinusFront, PathCommand::Intersect, PathCommand::Exclude, PathCommand::MinusBack}) {
        command = which;
        std::vector<bool> seen[2];
        for (int old : {0, 1}) {
            open(body, {"a", "b", "c"});
            auto r = run(old ? 0ms : 4000ms);
            ASSERT_TRUE(r.changed) << r.message;
            EXPECT_EQ(r.legacy, old) << r.message << r.detail;
            auto name = which == PathCommand::Intersect ? "Intersection" : which == PathCommand::Exclude ? "Exclusion" :
                        which == PathCommand::MinusBack ? "Minus Back" : "Difference";
            if (old) EXPECT_NE(r.message.find(std::string(name) + " used"), std::string::npos) << r.message;
            EXPECT_EQ(pieces().back(), doc->getObjectById(which == PathCommand::MinusFront ? "a" : "b"));
            for (double y = 2.5; y < 110; y += 5) for (double x = 2.5; x < 120; x += 5) seen[old].push_back(covers({x, y}));
        }
        EXPECT_EQ(seen[0], seen[1]);
        EXPECT_NE(std::ranges::count(seen[0], true), 0);
        // With nothing left, the older method makes no changes either.
        open("<rect id='a' x='40' width='30' height='30'/><rect id='b' x='40' width='30' height='30'/><rect id='c' x='90' width='5' height='5'/>",
             which == PathCommand::Exclude || which == PathCommand::MinusBack ? std::vector<std::string>{"a", "b"} :
                                                                                std::vector<std::string>{"a", "b", "c"});
        auto r = run(0ms);
        EXPECT_FALSE(r.changed);
        EXPECT_TRUE(doc->getObjectById("a") && doc->getObjectById("b") && doc->getObjectById("c"));
    }
}

// Divide, Trim, Merge and Crop, on the drawings measured in Illustrator (brief: 01-pathfinder-measurements).
struct PiecesTest : CommandTest {
    // What a point shows, from the back: r, g, b, - for no fill, and + after a piece that has a stroke.
    std::string at(double x, double y) {
        std::string seen;
        for (auto path : pieces()) {
            if (!(*path->curve() * path->i2doc_affine()).winding(Geom::Point(x, y))) continue;
            seen += fill(path);
            if (!path->style->stroke.isNone()) seen += "+";
        }
        return seen;
    }
    static char fill(SPItem *item) {
        auto &fill = item->style->fill;
        if (fill.isNone()) return '-';
        if (fill.isPaintserver()) return '%';
        auto colour = fill.getColor().toRGBA();
        return colour == 0xff0000ff ? 'r' : colour == 0x00ff00ff ? 'g' : colour == 0x0000ffff ? 'b' : colour == 0x000000ff ? 'k' : '?';
    }
    // From the back, the pieces that carry on an object's name.
    std::string names() {
        std::string result;
        for (auto path : pieces()) {
            auto id = std::string(path->getId());
            if (id.size() == 1) result += id;
        }
        return result;
    }
    std::vector<SPPath *> cut(PathCommand which, std::string const &body, std::vector<std::string> ids = {"a", "b"}) {
        command = which;
        open(body, ids);
        auto r = run();
        EXPECT_TRUE(r.changed) << r.message << r.detail;
        EXPECT_FALSE(r.legacy);
        EXPECT_LT(r.writing, .11);
        return pieces();
    }
    void refuse(PathCommand which, std::string const &body, std::string const &why, std::vector<std::string> ids = {"a", "b"}) {
        command = which;
        open(body, ids);
        refuses(why);
    }
    static std::string square(char const *id, int x, std::string const &look, int size = 60) {
        return "<rect id='" + std::string(id) + "' x='" + std::to_string(x) + "' y='" + std::to_string(x) + "' width='" +
               std::to_string(size) + "' height='" + std::to_string(size) + "' style='" + look + "'/>";
    }
};
auto const Divide = PathCommand::Divide, Trim = PathCommand::Trim, Merge = PathCommand::Merge, Crop = PathCommand::Crop;
std::string const penned = "fill:red;stroke:#000;stroke-width:2", thick = "stroke:lime;stroke-width:5";

TEST_F(PiecesTest, ReuniteSavedPieces)
{
    // The editor chooses the precision. Save and reparse the actual XML.
    // No access to contact records or to the pre-save control points on reload.
    unsigned state=74231;
    auto next=[&]() { state=1664525*state+1013904223; return int(state>>24)%15; };
    for (int i=0;i<32;++i) {
        int x=38+next(), y=38+next();
        std::string curve;
        switch (i%4) {
            case 0: curve="L94 "+std::to_string(10+next()); break;
            case 1: curve="C10 15 94 20 94 20"; break;
            case 2: curve="C28 "+std::to_string(next())+" 65 32 94 20"; break;
            default: curve="A110 85 0 0 1 94 20"; break;
        }
        auto body="<path id='a' fill='blue' d='M10 15"+curve+"L92 76L10 75Z'/>"
                  "<path id='b' fill='red' d='M"+std::to_string(x)+" 1L72 0L70 94L"+std::to_string(y)+" 94Z'/>";
        auto sample=[&] {
            Geom::PathVector paths;
            for (auto p:pieces()) for (auto &c:*p->curve()) paths.push_back(c);
            return paths;
        };
        open(body);
        ASSERT_TRUE(result());
        auto direct=sample();
        for (auto op:{Divide,Trim}) {
            SCOPED_TRACE(body+(op==Divide?" divide":" trim"));
            auto separate=cut(op,body);
            ASSERT_GE(separate.size(),2);
            auto id=std::string(sel->single()->getId());
            auto saved=sp_repr_save_buf(doc->getReprDoc());
            sel.reset();
            doc=SPDocument::createNewDocFromMem(saved.raw());
            ASSERT_TRUE(doc);
            doc->ensureUpToDate();
            sel=std::make_unique<ObjectSet>(doc.get());
            auto group=doc->getObjectById(id);
            ASSERT_TRUE(group);
            sel->add(group);
            auto u=unite_paths(*sel);
            EXPECT_TRUE(u.changed && !u.legacy) << u.message << u.detail;
            if (!u.changed || u.legacy) continue;
            auto joined=sample();
            EXPECT_EQ(joined.size(),direct.size());
            for (double a=3.31;a<100;a+=7) for (double b=4.13;b<100;b+=7)
                EXPECT_EQ(bool(joined.winding({a,b})),bool(direct.winding({a,b})));
            auto check=[](auto const &a,auto const &b) {
                for (auto &p:a) for (size_t j=0;j<p.size();++j) for (int k=0;k<12;++k) {
                    double d=0;
                    ASSERT_TRUE(b.nearestTime(p[j].pointAt(k/12.),&d));
                    ASSERT_LE(d,.00378);
                }
            };
            check(direct,joined);
            check(joined,direct);
        }
    }
}

TEST_F(PiecesTest, OverlapByAHairIsKept)
{
    // The boxes overlap by half a micrometre on the page. That is real: neither a reason to
    // refuse nor to join them.
    for (auto &[hair, x, y] : {std::tuple(.002, "49.998", ".002"), std::tuple(.0008, "49.9992", ".0008")}) {
        for (auto group : {"<g>", "<g transform='scale(4)'>"}) {
            auto out = cut(Divide, group + std::string("<rect id='a' width='50' height='30'/><rect id='b' x='") + x +
                                       "' width='50' height='30'/></g>");
            ASSERT_EQ(out.size(), 3);
            double narrow = 100;
            for (auto p : out) narrow = std::min(narrow, p->curve()->boundsExact()->width());
            EXPECT_NEAR(narrow, hair, 1e-6);
        }
        // A step of that height in the outline of both.
        auto joined = cut(PathCommand::Unite, "<rect id='a' width='50' height='30'/><rect id='b' x='40' y='" + std::string(y) +
                                                  "' width='50' height='30'/>");
        ASSERT_EQ(joined.size(), 1);
        EXPECT_EQ(joined[0]->curve()->front().size_default(), 8);
    }
}

TEST_F(PiecesTest, EndpointOnSideAndSeveralTips)
{
    for (auto side:{"M0 0H200V60H0Z","M0 0C0 0 200 0 200 0V60H0Z"}) {
        auto base="<path id='a' d='"+std::string(side)+"'/>";
        open(base+"<path id='b' d='M100 0L180 -1L180 -12Z'/>"
                  "<path id='c' d='M100 0L20 -1L30 -25Z'/>"
                  "<path id='d' d='M100 0L80 -40L115 -40Z'/>",{"a","b","c","d"});
        auto out=apart("d");
        ASSERT_EQ(out.size(),4);
        size_t n=0;
        for (auto p:out) n+=p->curve()->front().size_default();
        EXPECT_LE(n,14);
    }
}

TEST_F(PiecesTest, RoundedEndsOnlyMeetAtOnePoint)
{
    std::string body="<path id='a' d='M60 30C60 46.568542 46.568542 60 30 60C13.431458 60 0 46.568542 0 30"
                     "C0 13.431458 13.431458 0 30 0C46.568542 0 60 13.431458 60 30Z'/>"
                     "<path id='b' d='M120 30C120 46.568542 106.568542 60 90 60C73.431458 60 60 46.568542 60 30"
                     "C60 13.431458 73.431458 0 90 0C106.568542 0 120 13.431458 120 30Z'/>";
    for (auto op:{PathCommand::Unite,PathCommand::Exclude}) {
        auto out=cut(op,body);
        ASSERT_EQ(out.size(),2);
        for (auto p:out) EXPECT_EQ(p->curve()->front().size_default(),4);
    }
}

TEST_F(PiecesTest, ThreeBoxesRetractedHandles)
{
    auto box=[](std::string id, int x, int y, int width, std::string color) {
        auto p=std::to_string(x), q=std::to_string(x+width);
        auto r=std::to_string(y), s=std::to_string(y+50);
        std::string a=p+" "+r,b=q+" "+r,c=q+" "+s,d=p+" "+s;
        auto side=[](auto u,auto v){return "C"+u+" "+v+" "+v;};
        return "<path id='"+id+"' fill='"+color+"' d='M"+a+side(a,b)+side(b,c)+side(c,d)+side(d,a)+"Z'/>";
    };
    auto body=box("a",465,470,50,"red")+box("b",515,470,50,"blue")+box("c",465,520,100,"lime");
    for (auto which:{Divide, Trim, Merge}) {
        ASSERT_EQ(cut(which,body,{"a","b","c"}).size(),3);
        EXPECT_EQ(at(475,480),"r");
        EXPECT_EQ(at(525,480),"b");
        EXPECT_EQ(at(525,530),"g");
    }
}

TEST_F(PiecesTest, DivideGivesEachAreaThePaintOnTop)
{
    auto const body = "<rect id='under' width='9' height='9'/>" + square("a", 0, penned) + "<rect id='between' width='9' height='9'/>" +
                      square("b", 30, "fill:blue;" + thick) + "<rect id='above' width='9' height='9'/>";
    auto out = cut(Divide, body, {"b", "a"});
    EXPECT_EQ(out.size(), 3);
    EXPECT_EQ(at(10, 40) + at(40, 40) + at(80, 80), "r+b+b+");
    EXPECT_EQ(names(), "ab");
    EXPECT_EQ(out.back()->getId(), std::string("b"));
    EXPECT_EQ((*out.back()->curve())[0].size(), 6); // the larger one
    auto group = sel->single();
    ASSERT_TRUE(is<SPGroup>(group));
    EXPECT_EQ(doc->getObjectById("under")->getNext(), doc->getObjectById("between"));
    EXPECT_EQ(doc->getObjectById("between")->getNext(), group);
    EXPECT_EQ(group->getNext(), doc->getObjectById("above"));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_FALSE(is<SPPath>(doc->getObjectById("a")) || is<SPPath>(doc->getObjectById("b")));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_TRUE(is<SPPath>(doc->getObjectById("b")));
    // The front lets the back through: the overlap is there twice, and its stroke only below.
    for (auto look : {"opacity:.6", "fill-opacity:.6", "mix-blend-mode:multiply"}) {
        EXPECT_EQ(cut(Divide, square("a", 0, penned) + square("b", 30, "fill:blue;" + thick + ";" + look)).size(), 4);
        EXPECT_EQ(at(10, 40) + " " + at(40, 40) + " " + at(80, 80), "r+ r+b b+") << look;
    }
    auto over = square("b", 30, "fill:blue");
    over.insert(over.size() - 2, " proof:overprint='fill'");
    EXPECT_EQ(cut(Divide, square("a", 0, penned) + over).size(), 4);
    EXPECT_EQ(at(40, 40), "r+b");
    for (auto p : pieces()) EXPECT_EQ(p->getAttribute("proof:overprint") != nullptr, fill(p) == 'b');
}

TEST_F(PiecesTest, DivideWithoutFills)
{
    // An area whose front has no fill keeps the fill and stroke behind it.
    EXPECT_EQ(cut(Divide, square("a", 0, penned) + square("b", 30, "fill:none;" + thick)).size(), 3);
    EXPECT_EQ(at(10, 40) + " " + at(40, 40) + " " + at(80, 80), "r+ r+ -+");
    EXPECT_NEAR(cast<SPItem>(doc->getObjectById("b"))->style->stroke_width.computed, 5, 1e-9);
    EXPECT_EQ(cut(Divide, square("a", 0, "fill:none;stroke:#000;stroke-width:2") + square("b", 30, "fill:none;" + thick)).size(), 3);
    for (auto p : pieces()) {
        bool const front = !(*p->curve()).winding({10, 40}) && !(*p->curve()).winding({40, 40});
        EXPECT_NEAR(p->style->stroke_width.computed, front ? 5 : 2, 1e-9);
    }
    // A line cuts, and goes. So does one that crosses itself.
    EXPECT_EQ(cut(Divide, square("a", 0, "fill:red") + "<path id='b' d='M-9 20H90' style='fill:none;stroke:#000'/>").size(), 2);
    EXPECT_EQ(names(), "a");
    EXPECT_EQ(at(30, 10) + at(30, 50), "rr");
    EXPECT_EQ(cut(Divide, "<path id='a' d='M20 -9V90 M-9 30C40 0 40 60 90 30' style='fill:none;stroke:#000'/>" + square("b", 0, "fill:blue")).size(), 4);
    // One that stops inside doesn't.
    EXPECT_EQ(cut(Divide, square("a", 0, "fill:red") + "<path id='b' d='M-9 20H30' style='fill:none;stroke:#000'/>").size(), 1);
    EXPECT_FALSE(is<SPGroup>(sel->single()));
    refuse(Divide, "<path id='a' d='M-9 20H30' style='fill:none;stroke:#000'/><path id='b' d='M9 0V30' style='fill:none;stroke:#000'/>", "encloses no area");
    // An open path with a fill is closed.
    EXPECT_EQ(cut(Divide, "<path id='a' d='M0 0H80V60' style='fill:red'/>" + square("b", 30, "fill:blue")).size(), 3);
    EXPECT_EQ(at(50, 10) + at(70, 45) + at(50, 80), "rbb");
}

TEST_F(PiecesTest, DivideHolesNestingAndContact)
{
    // The hole of a path is not an area with a paint.
    auto const ring = "<path id='a' fill-rule='evenodd' d='M0 0H80V80H0Z M20 20H60V60H20Z' style='fill:red'/>";
    EXPECT_EQ(cut(Divide, ring + square("b", 70, "fill:blue")).size(), 3);
    EXPECT_EQ(at(40, 40) + "|" + at(10, 10) + at(75, 75), "|rb");
    EXPECT_EQ(cut(Divide, square("a", 0, "fill:red", 90) + square("b", 20, "fill:blue", 30)).size(), 2);
    EXPECT_EQ(cast<SPPath>(doc->getObjectById("a"))->curve()->size(), 2);
    EXPECT_EQ(cut(Divide, square("a", 0, "fill:red") + square("b", 0, "fill:blue")).size(), 1);
    EXPECT_EQ(at(30, 30), "b");
    EXPECT_FALSE(doc->getObjectById("a"));
    EXPECT_EQ(cut(Divide, square("a", 0, "fill:red") + square("b", 60, "fill:blue")).size(), 2);
    // One path on its own: its separate parts, and where it crosses itself.
    EXPECT_EQ(cut(Divide, "<path id='a' d='M0 0H20V20H0Z M40 0H60V20H40Z' style='fill:red'/>", {"a"}).size(), 2);
    auto three = square("a", 0, "fill:red") + square("c", 20, "fill:lime") + square("b", 40, "fill:blue");
    EXPECT_EQ(cut(Divide, three, {"a", "b", "c"}).size(), 7); // The middle one shows in two corners.
    EXPECT_EQ(at(10, 10) + at(30, 30) + at(50, 50) + at(70, 70) + at(90, 90), "rgbbb");
    EXPECT_EQ(names(), "acb");
}

TEST_F(PiecesTest, TrimAndMergeTakeStrokesAway)
{
    for (auto which : {Trim, Merge}) {
        EXPECT_EQ(cut(which, square("a", 0, penned) + square("b", 30, "fill:blue;" + thick)).size(), 2);
        EXPECT_EQ(at(10, 40) + at(40, 40) + at(80, 80), "rbb");
        EXPECT_EQ((*pieces().back()->curve())[0].size(), 6); // An anchor where the back meets it, as in Illustrator.
        // As in Illustrator, a front that shows the back is cut along it.
        EXPECT_EQ(cut(which, square("a", 0, penned) + square("b", 30, "fill:blue;opacity:.6;" + thick)).size(), 4);
        EXPECT_EQ(at(10, 40) + " " + at(40, 40) + " " + at(80, 80), "r rb b");
        // What has no fill goes, whether in front or behind, and cuts nothing.
        EXPECT_EQ(cut(which, square("a", 0, penned) + square("b", 30, "fill:none;" + thick)).size(), 1);
        EXPECT_EQ(at(40, 40), "r");
        EXPECT_FALSE(doc->getObjectById("b"));
        EXPECT_EQ(cut(which, square("a", 0, "fill:none;stroke:#000") + square("b", 30, "fill:blue")).size(), 1);
        EXPECT_EQ(cut(which, square("a", 0, penned) + "<path id='b' d='M-9 20H90' style='fill:none;stroke:#000'/>").size(), 1);
        EXPECT_EQ((*pieces().back()->curve())[0].size(), 4);
        refuse(which, square("a", 0, "fill:none;stroke:#000") + square("b", 30, "fill:none;stroke:#000"), "has a fill");
        refuse(which, square("a", 0, "fill:red"), "at least two", {"a"});
        auto three = square("a", 0, "fill:red") + square("c", 20, "fill:lime") + square("b", 40, "fill:blue");
        EXPECT_EQ(cut(which, three, {"a", "b", "c"}).size(), 3);
        EXPECT_EQ(at(10, 10) + at(30, 30) + at(50, 50) + at(90, 90), "rgbb");
    }
    // Markers are part of the stroke, also from an attribute.
    auto p = cut(Trim, "<defs><marker id='m' markerWidth='9' markerHeight='9'><path d='M0 0H9V9Z'/></marker></defs>"
                 "<path id='a' stroke='#000' marker-start='url(#m)' proof:overprint='fill stroke' d='M0 0H50V50H0Z' style='fill:red;marker-end:url(#m)'/>" +
                 square("b", 30, "fill:blue")).front();
    EXPECT_FALSE(p->hasMarkers());
    EXPECT_STREQ(p->getAttribute("proof:overprint"), "fill");
}

TEST_F(PiecesTest, MergeJoinsEqualNeighbours)
{
    auto const two = square("a", 0, "fill:red") + square("c", 30, "fill:red;stroke:#000");
    EXPECT_EQ(cut(Trim, two, {"a", "c"}).size(), 2);
    EXPECT_EQ(cut(Merge, two, {"a", "c"}).size(), 1);
    EXPECT_EQ(names(), "c");
    EXPECT_EQ((*pieces().back()->curve())[0].size(), 8);
    // Side by side, but not at a corner, and not through what lies between them.
    EXPECT_EQ(cut(Merge, "<rect id='a' width='40' height='40' fill='red'/><rect id='b' x='40' width='40' height='40' fill='#ff0000'/>").size(), 1);
    EXPECT_EQ(cut(Merge, "<rect id='a' width='40' height='40' fill='red'/><rect id='b' x='40' y='40' width='40' height='40' fill='red'/>").size(), 2);
    EXPECT_EQ(cut(Merge, two + "<rect id='b' x='-5' y='28' width='99' height='34' fill='blue'/>", {"a", "b", "c"}).size(), 3);
    // Anything that would print differently keeps them apart.
    for (auto look : {"fill:#fe0000", "fill:red;opacity:.5", "fill:red;fill-opacity:.5", "fill:red;mix-blend-mode:multiply"}) {
        EXPECT_GE(cut(Merge, square("a", 0, "fill:red") + square("b", 30, look)).size(), 2) << look;
    }
    auto over = square("b", 30, "fill:red");
    over.insert(over.size() - 2, " proof:overprint='fill'");
    EXPECT_EQ(cut(Merge, square("a", 0, "fill:red") + over).size(), 4);
    // Two that are equally see-through are darker where both are.
    EXPECT_EQ(cut(Merge, square("a", 0, "fill:red;opacity:.5") + square("b", 30, "fill:red;opacity:.5")).size(), 4);
    EXPECT_EQ(at(10, 10) + " " + at(40, 40), "r rr");
}

TEST_F(PiecesTest, CropKeepsWhatIsInside)
{
    // The front shape only cuts. Its look doesn't matter, and it goes.
    for (auto look : {"fill:blue", "fill:none;stroke:#000", "fill:blue;opacity:.3"}) {
        auto body = square("a", 0, penned) + square("c", 20, "fill:lime;" + thick) + square("b", 40, look);
        EXPECT_EQ(cut(Crop, body, {"a", "b", "c"}).size(), 1);
        EXPECT_EQ(at(50, 50) + at(30, 30) + at(90, 90), "g");
        EXPECT_EQ(names(), "c");
        EXPECT_FALSE(doc->getObjectById("a") || doc->getObjectById("b"));
        EXPECT_EQ(sel->single(), pieces().back());
    }
    EXPECT_EQ(cut(Crop, square("a", 0, "fill:red") + square("c", 20, "fill:lime;opacity:.5") + square("b", 10, "fill:blue"), {"a", "b", "c"}).size(), 4);
    EXPECT_EQ(at(15, 15) + " " + at(40, 40) + " " + at(65, 65) + " " + at(5, 5), "r rg g ");
    refuse(Crop, square("a", 0, "fill:red") + square("b", 70, "fill:blue"), "nothing would be left");
    refuse(Crop, square("a", 0, "fill:none;stroke:#000") + square("b", 30, "fill:blue"), "nothing with a fill behind");
    refuse(Crop, square("a", 0, "fill:red") + "<path id='b' d='M-9 20H90' style='fill:none;stroke:#000'/>", "in front and encloses no area");
    // Type and coloured letters can cut too.
    cut(Crop, square("a", 0, "fill:red") + "<text id='b' x='5' y='50' style='font-size:50px;font-family:Arial;font-weight:bold'>"
        "<tspan style='fill:lime'>I</tspan><tspan style='fill:blue'>I</tspan></text>");
    EXPECT_EQ(pieces().size(), 2);
}

TEST_F(PiecesTest, EachPieceStaysInItsOwnCoordinates)
{
    // A turned circle, a mirrored and stretched square and a curved path in a scaled group, each with a stroke that a
    // change of coordinates would make wider. The areas must still meet along one line.
    std::string const body =
        "<circle id='a' r='30' transform='translate(60 60) rotate(33) scale(1.3)' style='fill:red;stroke:#000;stroke-width:2'/>"
        "<g transform='translate(9 5) scale(.5)' style='fill:lime'><g id='g' transform='scale(2)'>"
        "<path id='c' d='M40 40C60 20 120 40 100 70S50 110 40 40Z' style='stroke:#000;stroke-width:3' transform='rotate(7)'/></g></g>"
        "<rect id='b' width='40' height='30' transform='matrix(-1.2 .3 .2 .9 110 50)' style='fill:blue;stroke:#000;stroke-width:4'/>";
    open(body, {"a", "b", "g"});
    std::map<std::string, Geom::PathVector> before;
    for (auto id : {"a", "b", "c"}) {
        auto shape = cast<SPShape>(doc->getObjectById(id));
        before[id] = *shape->curve() * shape->i2doc_affine();
    }
    for (auto which : {Divide, Trim}) {
        cut(which, body, {"a", "b", "g"});
        EXPECT_FALSE(doc->getObjectById("g"));
        std::map<double, double> widths;
        for (auto p : pieces()) {
            auto id = fill(p) == 'r' ? 'a' : fill(p) == 'b' ? 'b' : 'c';
            auto now = p->i2doc_affine();
            auto was = std::map<char, Geom::Affine>{{'a', Geom::Scale(1.3) * Geom::Rotate::from_degrees(33) * Geom::Translate(60, 60)},
                {'b', Geom::Affine(-1.2, .3, .2, .9, 110, 50)}, {'c', Geom::Rotate::from_degrees(7) * Geom::Translate(9, 5)}}[id];
            for (int i = 0; i < 6; ++i) EXPECT_NEAR(now[i], was[i], 1e-9) << id;
            if (which == Divide) EXPECT_NEAR(p->style->stroke_width.computed, id == 'a' ? 2 : id == 'b' ? 4 : 3, 1e-9);
            else EXPECT_TRUE(p->style->stroke.isNone());
        }
        unsigned wrong = 0, inside = 0;
        for (double y = .37; y < 130; y += 1.1) for (double x = .41; x < 130; x += 1.1) {
            Geom::Point point(x, y);
            std::string want = before["b"].winding(point) ? "b" : before["c"].winding(point) ? "g" : before["a"].winding(point) ? "r" : "";
            auto seen = at(x, y);
            std::erase(seen, '+');
            inside += !want.empty();
            wrong += seen != want;
        }
        EXPECT_EQ(wrong, 0);
        EXPECT_GT(inside, 3000);
    }
}

TEST_F(PiecesTest, GradientsStayWhereTheyWere)
{
    std::string const defs =
        "<defs><linearGradient id='v'><stop stop-color='red'/><stop offset='1' stop-color='blue'/></linearGradient>"
        "<linearGradient id='box' xlink:href='#v'/><radialGradient id='user' xlink:href='#v' gradientUnits='userSpaceOnUse' cx='30' cy='30' r='30'/>"
        "<radialGradient id='thin' cx='.5' cy='.5' r='.5'><stop stop-color='red'/><stop offset='1' stop-color='red' stop-opacity='0'/></radialGradient></defs>";
    // Sized to its shape: every piece gets the one gradient that covers the whole shape.
    auto out = cut(Divide, defs + "<rect id='a' x='10' y='10' width='60' height='40' transform='scale(2)' style='fill:url(#box)'/>" + square("b", 80, "fill:blue"));
    EXPECT_EQ(out.size(), 3);
    auto gradient = cast<SPLinearGradient>(out.front()->style->getFillPaintServer());
    ASSERT_TRUE(gradient);
    EXPECT_NE(std::string(gradient->getId()), "box");
    EXPECT_EQ(gradient->getUnits(), SP_GRADIENT_UNITS_USERSPACEONUSE);
    EXPECT_NEAR((Geom::Point(gradient->x1.computed, gradient->y1.computed) * gradient->gradientTransform)[0], 10, 1e-6);
    EXPECT_NEAR((Geom::Point(gradient->x2.computed, gradient->y2.computed) * gradient->gradientTransform)[0], 70, 1e-6);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_STREQ(doc->getObjectById("a")->getAttribute("style"), "fill:url(#box)");
    // One that is opaque hides what is under it. One that fades does not.
    EXPECT_EQ(cut(Trim, defs + square("a", 0, "fill:red") + square("b", 0, "fill:url(#user)")).size(), 1);
    EXPECT_STREQ(cast<SPPath>(sel->single())->style->getFillPaintServer()->getId(), "user");
    EXPECT_EQ(cut(Trim, defs + square("a", 0, "fill:red") + square("b", 0, "fill:url(#thin)")).size(), 2);
    refuse(Trim, "<defs><pattern id='p' width='.5' height='.5'><rect width='9' height='9'/></pattern></defs>" + square("a", 0, "fill:url(#p)") +
           square("b", 30, "fill:blue"), "sized to the whole shape");
}

TEST_F(PiecesTest, ShapesFromOtherPlaces)
{
    // From another layer: what the layer gave is written out, and what the new one gives must not colour it.
    std::string const layers =
        "<g inkscape:groupmode='layer' id='low' transform='translate(5 0)' style='stroke:#000;stroke-width:3'><rect id='a' width='60' height='60'/>"
        "<g id='g' style='fill:lime'><rect id='c' y='70' width='60' height='60'/></g></g>"
        "<g inkscape:groupmode='layer' id='hi' transform='scale(2)' style='fill:blue'><rect id='b' x='20' y='10' width='30' height='60'/></g>";
    cut(Divide, layers, {"a", "b", "g"});
    EXPECT_EQ(sel->single()->parent, doc->getObjectById("hi"));
    EXPECT_FALSE(doc->getObjectById("g"));
    auto a = cast<SPPath>(doc->getObjectById("a")), c = cast<SPPath>(doc->getObjectById("c")), b = cast<SPPath>(doc->getObjectById("b"));
    ASSERT_TRUE(a && b && c);
    EXPECT_EQ(fill(a), 'k');
    EXPECT_EQ(fill(c), 'g');
    EXPECT_EQ(fill(b), 'b');
    for (auto p : {a, c}) {
        EXPECT_FALSE(p->style->stroke.isNone());
        EXPECT_NEAR(p->style->stroke_width.computed, 3, 1e-9);
        auto m = p->i2doc_affine();
        for (int i = 0; i < 6; ++i) EXPECT_NEAR(m[i], Geom::Affine(Geom::Translate(5, 0))[i], 1e-9);
    }
    EXPECT_TRUE(b->style->stroke.isNone());
    // A look that one layer has and the other doesn't can't come along.
    auto faded = layers;
    faded.replace(faded.find("stroke:#000"), 11, "opacity:.5;");
    refuse(Divide, faded, "group opacity", {"a", "b"});
    faded = layers;
    faded.replace(faded.find("fill:blue"), 9, "opacity:.5");
    refuse(Divide, faded, "group opacity", {"a", "b"});
    // In one and the same layer it changes nothing.
    cut(Divide, "<g inkscape:groupmode='layer' id='low' style='opacity:.5'>" + square("a", 0, "fill:red") + square("b", 30, "fill:blue") + "</g>");
    EXPECT_EQ(at(40, 40), "b");
    for (auto attr : {"style='opacity:.5'", "style='mix-blend-mode:multiply'", "style='isolation:isolate'"}) {
        refuse(Trim, square("a", 0, "fill:red") + "<g id='b' " + attr + "><rect width='9' height='9'/></g>", "“b”");
    }
}

TEST_F(PiecesTest, ClonesTypeAndPictures)
{
    std::string const source = "<defs><rect id='source' width='40' height='40' style='fill:lime;stroke:red'/></defs>";
    auto out = cut(Divide, source + "<use id='a' xlink:href='#source' x='5'/><use id='b' xlink:href='#source' transform='translate(20 20) scale(2)' style='opacity:.5'/>");
    EXPECT_EQ(out.size(), 4);
    EXPECT_EQ(at(10, 10) + " " + at(30, 30) + " " + at(80, 80), "g+ g+g g+");
    EXPECT_NEAR(out.back()->style->opacity.as_double(), .5, 1e-6);
    EXPECT_TRUE(doc->getObjectById("source"));
    // An original and its clone at once. A clone that wasn't selected follows the largest piece.
    out = cut(Divide, square("a", 0, "fill:red") + "<use id='b' xlink:href='#a' x='30' y='30'/><use id='later' xlink:href='#a' x='200'/>");
    EXPECT_EQ(out.size(), 3);
    EXPECT_EQ(at(10, 10) + at(40, 40) + at(80, 80), "rrr");
    EXPECT_EQ(cast<SPUse>(doc->getObjectById("later"))->trueOriginal(), doc->getObjectById("a"));
    cut(Divide, square("a", 0, "fill:red") + "<text id='b' x='10' y='50' style='font-size:50px;font-family:Arial;font-weight:bold;fill:blue'>I</text>");
    EXPECT_EQ(pieces().size(), 2);
    refuse(Divide, square("a", 0, "fill:red") + "<text id='b' x='10' y='50' style='font-size:50px;font-family:Arial'>"
           "<tspan style='fill:lime'>I</tspan><tspan style='fill:blue'>I</tspan></text>", "more than one colour");
    refuse(Divide, square("a", 0, "fill:red") + "<image id='b' width='9' height='9'/>", "is a picture");
    refuse(Trim, "<defs><clipPath id='e'><rect width='200' height='200'/></clipPath></defs>" + square("a", 0, "fill:red") +
           "<rect id='b' width='50' height='50' clip-path='url(#e)'/>", "has a clip");
    refuse(Divide, "<defs><filter id='e'><feGaussianBlur stdDeviation='2'/></filter></defs>" + square("a", 0, "fill:red") +
           "<rect id='b' width='50' height='50' filter='url(#e)'/>", "has a filter");
    // Out of time there is no older method to fall back on.
    command = Divide;
    open(square("a", 0, "fill:red") + square("b", 30, "fill:blue"));
    auto r = run(0ms);
    EXPECT_FALSE(r.changed || r.legacy);
    EXPECT_NE(r.message.find("Fracture"), std::string::npos) << r.message;
    EXPECT_FALSE(is<SPPath>(doc->getObjectById("a")));
}

TEST_F(UniteTest, RefuseBeforeUnlinkingOrRemovingAnEffect)
{
    open("<defs><inkscape:path-effect id='pe' effect='bool_op' operation='diff' operand-path='#cut' "
         "lpeversion='1' hide-linked='true'/></defs><path id='cut' d='M50 10H60V20H50Z'/>"
         "<path id='a' inkscape:path-effect='#pe' inkscape:original-d='M30 0H80V40H30Z' d='M30 0H80V40H30Z'/>"
         "<use id='u' xlink:href='#a' x='20'/><image id='b' width='5' height='5'/>", {"a","u","b"});
    doc->getObjectById("a")->setAttribute("inkscape:label", "Before");
    DocumentUndo::done(doc.get(), RC_("Undo", "Prior change"), "");
    auto before = sp_repr_save_buf(doc->getReprDoc());
    auto selected = sel->items_vector();
    auto r = unite_paths(*sel);
    EXPECT_FALSE(r.changed);
    EXPECT_EQ(before, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_EQ(selected, sel->items_vector());
    EXPECT_TRUE(is<SPUse>(doc->getObjectById("u")));
    EXPECT_TRUE(cast<SPPath>(doc->getObjectById("a"))->hasPathEffect());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    EXPECT_FALSE(doc->getObjectById("a")->label());
    EXPECT_FALSE(DocumentUndo::undo(doc.get()));
}

TEST_F(UniteTest, LegacyCallersStillTakeBackStyle)
{
    open(back + front);
    sel->pathUnion(true, true);
    auto p = cast<SPPath>(sel->single());
    ASSERT_TRUE(p);
    EXPECT_STREQ(p->getAttribute("d"), "M 0 0 L 0 40 L 20 40 L 40 40 L 60 40 L 60 0 L 40 0 L 20 0 L 0 0 z ");
}

std::string row(int n, int kind, int trial)
{
    auto number = [](double x) { return sp_svg_number_write_de(x, Util::get_default_numeric_precision(), -8); };
    double angle = kind >= 2 ? (17 + 3.1 * trial) * M_PI / 180 : 0;
    double u = std::cos(angle), v = std::sin(angle), side = 37.123456789;
    std::string body;
    for (int i = 0; i < n; ++i) {
        double x = i * side, y = kind == 3 ? x : 0.;
        auto a = Geom::Affine(u, v, -v, u, 4351.397819 + trial * 10.137803 + x*u-y*v, 3200.237192 + x*v+y*u);
        auto element = kind == 1 ? "<circle r='" + number(side/2) + "'" :
                                   "<rect width='" + number(side) + "' height='" + number(side) + "'";
        body += element + " id='p" + std::to_string(i) + "' transform='" + sp_svg_transform_write(a) + "'/>";
    }
    return body;
}

TEST_F(UniteTest, FilePrecisionDoesNotCloseAnIntentionalGap)
{
    open(back + "<rect id='b' width='40' height='40' transform='translate(40.00001 0)'/>");
    EXPECT_EQ(apart().size(), 2);
    open("<rect id='a' width='10' height='10'/><rect id='b' width='10' height='10' x='10.00001'/>"
         "<rect id='c' width='10' height='10' transform='translate(4201.6789 15)'/>", {"a","b","c"});
    EXPECT_EQ(apart("c").size(), 3);
}

TEST_F(UniteTest, ShortSpellingWouldDestroyTheHole)
{
    auto prefs = Preferences::get();
    auto saved = Util::get_default_numeric_precision();
    prefs->setInt("/options/svgoutput/numericprecision", 8);
    open("<path id='a' d='M1000 0H1100V100H1000Z M1020 10V90H1020.00002V10Z'/>"
         "<rect id='b' x='1090' y='20' width='60' height='60'/>");
    auto r = unite_paths(*sel, 4s, false);
    prefs->setInt("/options/svgoutput/numericprecision", saved);
    ASSERT_TRUE(r.changed);
    ASSERT_FALSE(r.legacy) << r.detail;
    auto p = cast<SPPath>(sel->single());
    ASSERT_TRUE(p);
    ASSERT_EQ(p->curve()->size(), 2);
    auto data = std::string(p->getAttribute("d"));
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    ASSERT_TRUE(reopened->getObjectById("b"));
    EXPECT_EQ(data, reopened->getObjectById("b")->getAttribute("d"));
}

TEST_F(UniteTest, Snapped)
{
    auto mode = std::getenv("GK_SNAPS");
    bool automatic = !mode || std::string_view(mode) == "auto";
    auto prefs = Preferences::get();
    auto saved = Util::get_default_numeric_precision();
    for (int digits : {8, 10}) {
        prefs->setInt("/options/svgoutput/numericprecision", digits);
        for (int kind : {0,1,2,3}) for (int n : {2, 6}) {
            int clean = 0, fallback = 0;
            double weld = 0;
            for (int trial = 0; trial < 12; ++trial) {
                std::vector<std::string> ids;
                for (int i = 0; i < n; ++i) ids.push_back("p" + std::to_string(i));
                open(row(n, kind, trial), ids);
                auto r = unite_paths(*sel, 4s, automatic);
                fallback += r.legacy;
                weld = std::max(weld, r.epsilon);
                ASSERT_TRUE(r.changed) << r.message;
                Geom::PathVector pv;
                for (auto p : pieces()) for (auto &path : *p->curve()) pv.push_back(path);
                auto count = pv.size();
                bool ok = count == 1;
                if (kind == 1 || kind == 3) {
                    std::map<Geom::Point, int> vertices;
                    for (auto &path : pv) for (auto &c : path) ++vertices[c.initialPoint()];
                    ok = count == n && std::ranges::count_if(vertices, [](auto v) { return v.second > 1; }) == n-1;
                }
                clean += ok;
                if (!ok || r.legacy) std::cout << "miss " << kind << " n=" << n << " trial=" << trial << " paths=" << count << " " << r.detail << "\n";
            }
            if (automatic) {
                EXPECT_EQ(fallback, 0);
                EXPECT_EQ(clean, 12) << kind << " count " << n << " digits " << digits;
            }
            std::cout << "snap " << digits << " kind=" << kind << " n=" << n << " clean=" << clean
                      << " older=" << fallback << " eps=" << weld << "\n";
        }
    }
    prefs->setInt("/options/svgoutput/numericprecision", saved);
}

TEST_F(UniteTest, RoundedJudgeDrawings)
{
    auto env = std::getenv("UNITE_SEEDS");
    // Ordinary suite includes both arc regressions. These are small
    // independent batches when running the wider availability study.
    int first = 6031, last = 6121;
    if (env) {
        ASSERT_EQ(std::sscanf(env, "%d,%d", &first, &last), 2);
    }
    // Keep K9's comparison and the reference grid unchanged. This checks
    // availability on the same families after an eight-digit SVG round trip.
    bool floor = std::getenv("GK_FLOOR");
    for (int seed = first; seed <= last; ++seed) {
        if (!env && seed != first && seed != last) continue;
        auto input = GKTest::Judge::drawing(seed, (seed/10 + seed%10)%9);
        std::ostringstream body;
        body.precision(8);
        for (int j : {0,1}) {
            auto &o = input.operands[j];
            body << "<path id='" << (j ? "b" : "a") << "' fill-rule='"
                 << (o.rule == Proof::GK::FillRule::EvenOdd ? "evenodd" : "nonzero") << "' transform='matrix(";
            for (int k = 0; k < 6; ++k) body << o.to_kernel[k] << ' ';
            body << ")' d='";
            auto put = [&](auto p) { body << p[0] << ' ' << p[1] << ' '; };
            for (auto &p : o.paths) {
                body << 'M';
                put(p.start);
                for (auto &c : p.commands) {
                    if (auto b = std::get_if<std::array<Geom::Point,2>>(&c.controls)) {
                        body << 'C';
                        for (auto h : *b) put(h);
                    } else if (auto a = std::get_if<Proof::GK::ArcTo>(&c.controls)) {
                        body << 'A' << a->rx << ' ' << a->ry << ' ' << a->degrees << ' '
                             << a->large_arc << ' ' << a->sweep << ' ';
                    } else {
                        body << 'L';
                    }
                    put(c.end);
                }
                body << 'Z';
            }
            body << "'/>";
        }
        open(body.str());
        auto r = unite_paths(*sel, 4s, !floor);
        if (!floor && seed >= 6000 && seed < 6300) EXPECT_FALSE(r.legacy) << seed << " " << r.detail;
        EXPECT_TRUE(r.changed) << seed << " " << r.message;
        std::cout << "judge-menu " << seed << " " << (r.changed ? r.legacy ? "older" : "exact" : "refuse")
                  << " eps=" << r.epsilon << " " << r.detail << "\n";
    }
}

TEST_F(UniteTest, CheckWhatWasWritten)
{
    using namespace Proof::GK;
    auto paths = std::vector{GKTest::Fixtures::rectangle(0,0,10,10), GKTest::Fixtures::rectangle(11,0,10,10)};
    for (auto &p : paths) p.commands.push_back({p.start});
    CancelToken token;
    Work w({}, token);
    auto written = paths;
    EXPECT_TRUE(check_written(paths, written, 1e-6, 1e-4, w));
    // Test topology separately from the displacement limit.
    written[1].commands[0].end[0] = 9;
    EXPECT_FALSE(check_written(paths, written, 1e-6, 50, w));
    written = paths;
    for (auto &c : written[1].commands) c.end = c.end*.25 + Geom::Point(0, 1);
    written[1].start = written[1].start*.25 + Geom::Point(0, 1);
    EXPECT_FALSE(check_written(paths, written, 1e-6, 50, w));
    written = paths;
    written[0].commands[1].end[1] += .001;
    EXPECT_FALSE(check_written(paths, written, 1e-6, 1e-4, w));
    token.cancel();
    EXPECT_FALSE(check_written(paths, paths, 1e-6, 1e-4, w));
}

TEST_F(UniteTest, Timing)
{
    if (!std::getenv("GK_UNITE_TIME")) GTEST_SKIP();
    // Compare the actual old command (including undo) on copies of
    // the smoke's six inputs. Exclude file loading and process startup.
    if (auto folder = std::getenv("GK_UNITE_SHEET")) {
        for (auto name : {"Squares", "Circles", "Touch", "Hole", "Cubics", "Round"}) {
            std::ifstream file(std::string(folder) + "/" + name + "Union-source.svg");
            ASSERT_TRUE(file) << name;
            std::ostringstream stream;
            stream << file.rdbuf();
            auto svg = stream.str();
            auto begin = svg.find("<defs>");
            ASSERT_LT(begin, svg.size());
            auto body = svg.substr(begin, svg.find("</svg>")-begin);
            for (bool legacy : {true,false}) {
                std::vector<double> times;
                for (int n = 0; n < 9; ++n) {
                    open(body);
                    auto start = std::chrono::steady_clock::now();
                    if (legacy) sel->pathUnion(false,true);
                    else {
                        auto report = unite_paths(*sel);
                        ASSERT_TRUE(report.changed && !report.legacy) << name << report.detail;
                    }
                    times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
                    ASSERT_FALSE(pieces().empty());
                }
                std::ranges::sort(times);
                std::cout << "sheet " << name << (legacy ? " older " : " exact ") << times[4] << " ms\n";
            }
        }
    }
    for (int n : {2,20,100,300}) {
        std::string body;
        std::vector<std::string> ids;
        for (int i = 0; i < n; ++i) {
            ids.push_back("p" + std::to_string(i));
            body += "<circle id='" + ids.back() + "' r='28' cx='" + std::to_string(45*(i%20)+30) +
                    "' cy='" + std::to_string(45*(i/20)+30) + "'/>";
        }
        open(body, ids);
        auto start = std::chrono::steady_clock::now();
        auto r = unite_paths(*sel);
        auto total = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        EXPECT_TRUE(r.changed);
        EXPECT_FALSE(r.legacy) << r.detail;
        std::cout << "unite " << n << " snapshot=" << r.snapshot_ms << " map=" << r.map_ms
                  << " extract=" << r.extract_ms << " verify=" << r.verify_ms << " publish=" << r.commit_ms
                  << " total=" << total << "\n";
    }
}
}
