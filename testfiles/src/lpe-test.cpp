// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * LPE tests
 *//*
 * Authors: see git history
 *
 * Copyright (C) 2020 Authors
 *
 * Released under GNU GPL version 2 or later, read the file 'COPYING' for more information
 */

#include <gtest/gtest.h>
#include <2geom/sbasis-geometric.h>
#include <testfiles/lpespaths-test.h>
#include <src/document.h>
#include <src/inkscape.h>
#include <src/live_effects/lpe-bool.h>
#include <src/live_effects/lpe-powerstroke.h>
#include <src/object/sp-ellipse.h>
#include <src/object/sp-lpe-item.h>
#include <src/svg/svg.h>

using namespace Inkscape;
using namespace Inkscape::LivePathEffect;
using namespace std::literals;

class LPETest : public LPESPathsTest {
public:
    void run() {
        testDoc(svg);
    }
};

// A) FILE BASED TESTS
TEST_F(LPETest, Inkscape_0_92) { run(); }
TEST_F(LPETest, Inkscape_1_0)  { run(); }
TEST_F(LPETest, Inkscape_1_1)  { run(); }
TEST_F(LPETest, Inkscape_1_2)  { run(); }
TEST_F(LPETest, Inkscape_1_3)  { run(); }
// B) CUSTOM TESTS
TEST_F(LPETest, PowerStrokeKeepsWidthsWhenOpenedOrBroken)
{
    auto doc = SPDocument::createNewDocFromMem(R"(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">
          <defs><inkscape:path-effect id="width" effect="powerstroke" lpeversion="1.3"
                   offset_points="0.5,3 | 2.25,-1" scale_width="1"/></defs>
          <path id="p" inkscape:path-effect="#width" inkscape:original-d="M0 0 H100 V4 H0 Z" d="M0 0 H100 V4 H0 Z"/>
        </svg>)"sv);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPLPEItem>(doc->getObjectById("p"));
    ASSERT_TRUE(item);
    auto effect = dynamic_cast<LPEPowerStroke *>(item->getFirstPathEffectOfType(EffectType::POWERSTROKE));
    ASSERT_TRUE(effect);
    auto &knots = effect->offset_points;
    knots.set_scale_width(1);
    auto set_path = [&](char const *d) {
        auto const curve = Geom::paths_to_pw(sp_svg_read_pathv(d));
        knots.set_pwd2(curve, Geom::rot90(Geom::unitVector(Geom::derivative(curve), 1e-5)));
    };
    set_path("M0 0 H100 V4 H0 Z");
    ASSERT_EQ(knots.data().size(), 2u);
    // The handle at (50,3) is closer to the opposite edge at y=4 than its own at y=0.
    ASSERT_TRUE(Geom::are_near(knots.knot_get(0), Geom::Point(50, 3)));
    for (auto path : {"M100 0 V4 H0 V0 H100", "M100 0 V4 H0 M0 4 V0 H100"}) {
        SCOPED_TRACE(path);
        knots.recalculate_controlpoints(sp_svg_read_pathv(path));
        knots.read_from_SVG();
        ASSERT_EQ(knots.data().size(), 2u);
        EXPECT_EQ(knots.data()[0], Geom::Point(3.5, 3));
        EXPECT_EQ(knots.data()[1], Geom::Point(1.25, -1));
        set_path(path);
        EXPECT_TRUE(Geom::are_near(knots.knot_get(0), Geom::Point(50, 3)));
    }

    // Opening just one component of a compound path rotates its own
    // curves. A narrow return leg must not steal the width handle.
    auto check_open = [&](char const *before, char const *after, double start, double untouched) {
        SCOPED_TRACE(after);
        set_path(before);
        knots.param_setValue({Geom::Point(start + 0.5, 3), Geom::Point(untouched, -1)});
        auto const saved = knots.knot_get(1);
        knots.recalculate_controlpoints(sp_svg_read_pathv(after));
        knots.read_from_SVG();
        ASSERT_EQ(knots.data().size(), 2u);
        EXPECT_EQ(knots.data()[0], Geom::Point(start + 3.5, 3));
        EXPECT_EQ(knots.data()[1], Geom::Point(untouched, -1));
        set_path(after);
        EXPECT_TRUE(Geom::are_near(knots.knot_get(0), Geom::Point(50, 3)));
        EXPECT_TRUE(Geom::are_near(knots.knot_get(1), saved));
    };
    check_open("M0 0 H100 V4 H0 Z M200 0 H300",
               "M100 0 V4 H0 V0 H100 M200 0 H300", 0, 4.25);
    check_open("M200 0 H300 M0 0 H100 V4 H0 Z M400 0 H500",
               "M200 0 H300 M100 0 V4 H0 V0 H100 M400 0 H500", 1, 0.75);
    check_open("M200 0 H300 M0 0 H100 V4 H0 Z",
               "M200 0 H300 M100 0 V4 H0 V0 H100", 1, 0.75);
    check_open("M0 0 H100 V4 H0 Z M200 0 H300",
               "M100 0 V4 H0 M0 4 V0 H100 M200 0 H300", 0, 4.0);

    // Open two loops at once through the effect's normal adjustment.
    knots.param_setValue({Geom::Point(0.5, 3), Geom::Point(6.25, -3)});
    effect->doEffect_path(sp_svg_read_pathv("M0 0 H100 V4 H0 Z M200 0 H300 V4 H200 Z"));
    effect->adjustForNewPath();
    effect->doEffect_path(sp_svg_read_pathv("M100 0 V4 H0 V0 H100 M300 4 H200 V0 H300 V4"));
    knots.read_from_SVG();
    ASSERT_EQ(knots.data().size(), 2u);
    EXPECT_EQ(knots.data()[0], Geom::Point(3.5, 3));
    EXPECT_EQ(knots.data()[1], Geom::Point(4.25, -3));

    // The same number of curves alone cannot justify carrying the old times across.
    set_path("M0 0 H100");
    knots.param_setValue({Geom::Point(0.5, 3)});
    knots.recalculate_controlpoints(sp_svg_read_pathv("M0 0 H200"));
    knots.read_from_SVG();
    ASSERT_EQ(knots.data().size(), 1u);
    EXPECT_EQ(knots.data()[0], Geom::Point(0.25, 3));
}

// BOOL LPE
TEST_F(LPETest, Bool_canBeApplyedToNonSiblingPaths)
{
    constexpr auto svg = R"A(
<svg width='100' height='100'
  xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd'
  xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape'>
  <defs>
    <inkscape:path-effect
      id='path-effect1'
      effect='bool_op'
      operation='diff'
      operand-path='#circle1'
      lpeversion='1'
      hide-linked='true' />
  </defs>
  <path id='rect1'
    inkscape:path-effect='#path-effect1'
    sodipodi:type='rect'
    width='100' height='100' fill='#ff0000' />
  <g id='group1'>
    <circle id='circle1'
      r='40' cy='50' cx='50' fill='#ffffff' style='display:inline'/>
  </g>
</svg>)A"sv;

    auto doc = SPDocument::createNewDocFromMem(svg);
    doc->ensureUpToDate();

    auto lpe_item = cast<SPLPEItem>(doc->getObjectById("rect1"));
    ASSERT_TRUE(lpe_item);

    auto lpe_bool_op_effect = dynamic_cast<LPEBool *>(lpe_item->getFirstPathEffectOfType(EffectType::BOOL_OP));
    ASSERT_TRUE(lpe_bool_op_effect);

    auto operand_path = lpe_bool_op_effect->getParameter("operand-path")->param_getSVGValue();
    auto circle = cast<SPGenericEllipse>(doc->getObjectById(operand_path.substr(1)));
    ASSERT_TRUE(circle);
}
