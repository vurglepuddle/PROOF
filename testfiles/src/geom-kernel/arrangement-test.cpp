// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/arrangement.h"
#include "fixtures.h"
#include <gtest/gtest.h>
#include "geometry-reference.h"

namespace {
using namespace Proof::GK;
using namespace GKTest::Fixtures;
namespace R=GKTest::Ref;
using Paths=std::vector<Subpath>;
using Labels=std::vector<int64_t>;
Operand fill(Paths paths,FillRule rule=FillRule::NonZero) {return {std::move(paths),{},rule,false,0};}
Operand cut(Subpath p) {return {{std::move(p)},{},FillRule::NonZero,true,0};}
struct Check {
    CancelToken c;
    Work w{{},c};
    Map a;
    View v{};
    Diagnostics d;
    Check(std::vector<Operand> ops,size_t faces) {
        auto out=build_arrangement(std::make_shared<InputSet const>(InputSet{std::move(ops)}),{},{},c);
        d=std::move(out.diagnostics);
        if (!out.result) { ADD_FAILURE()<<d.stage<<" "<<out.result.detail; return; }
        a=*out.result.value;
        auto read=view(a,w);
        if (!read.result) { ADD_FAILURE()<<read.result.detail; return; }
        v=*read.result.value;
        EXPECT_EQ(v.faces.size(),faces);
        EXPECT_EQ(v.sides.size(),2*v.primitives.size());
        EXPECT_EQ(d.compared+d.skipped+d.unresolved,v.primitives.size()*8);
        std::vector<bool> covered(v.sides.size());
        for (size_t i=0;i<v.faces.size();++i) for (size_t h:v.faces[i].walks) {
            size_t k=h;
            do {
                if (covered.at(k)) { ADD_FAILURE()<<"walk repeated"; return; }
                covered[k]=true;
                auto &side=v.sides[k];
                EXPECT_EQ(v.sides[side.twin].twin,k);
                EXPECT_EQ(side.face,i);
                k=side.next;
            } while (k!=h);
        }
        EXPECT_EQ(std::count(covered.begin(),covered.end(),false),0);
    }
    size_t at(Point p,Labels const &expected) {
        auto id=locate(a,p,w);
        if (!id) { ADD_FAILURE()<<id.detail<<" at "<<p[0]<<","<<p[1]; return 0; }
        auto z=winding(a,*id.value);
        if (!z) { ADD_FAILURE()<<z.detail; return 0; }
        EXPECT_EQ(Labels(z.value->begin(),z.value->end()),expected);
        return *id.value;
    }
};

TEST(GKFaces, RetracedRegion)
{
    Check m({fill({polygon({{0,0},{20,0},{0,0}})})},1);
    m.at({9,3},{0});
    ASSERT_EQ(m.v.edges.size(),1);
    EXPECT_EQ(m.v.edges[0].sources.size(),2);
}
TEST(GKFaces, BridgeBetweenRings)
{
    Check m({fill({rectangle(0,0,10,10),rectangle(20,0,10,10)}),cut(polygon({{10,5},{20,5}},false))},3);
    m.at({5,3},{1,0}); m.at({23,5},{1,0}); m.at({12,4},{0,0});
    int bridges=0;
    for (auto &s:m.v.sides) bridges+=s.face==m.v.sides[s.twin].face;
    EXPECT_EQ(bridges,2);
}
TEST(GKFaces, HoleInsideHole)
{
    Check m({fill({circle(0,0,30),circle(0,0,20,true),circle(0,0,10)})},4);
    auto f=m.at({25,1},{1}),g=m.at({14,3},{0}),h=m.at({2,1},{1});
    EXPECT_NE(f,h); EXPECT_NE(g,0);
    ASSERT_TRUE(m.a);
    EXPECT_EQ(m.v.faces[g].walks.size(),2);
    EXPECT_GT(m.d.compared,0);
}
TEST(GKFaces, FigureEight)
{
    Check m({fill({polygon({{0,0},{10,10},{0,10},{10,0}})})},3);
    m.at({5,8},{1}); m.at({5,2},{-1}); m.at({2,5},{0});
}
TEST(GKFaces, ComponentInOneFace)
{
    Check m({fill({rectangle(0,0,20,10)}),fill({rectangle(10,0,20,10)}),
             fill({rectangle(12,2,5,5)})},5);
    m.at({3,4},{1,0,0}); m.at({11,2.5},{1,1,0}); m.at({15,4},{1,1,1}); m.at({23,6},{0,1,0});
}
TEST(GKFaces, SharedVertex)
{
    Check m({fill({rectangle(0,0,10,10),rectangle(10,10,10,10)})},3);
    EXPECT_NE(m.at({3,2},{1}),m.at({15,13},{1}));
    EXPECT_EQ(m.v.vertices.size(),7);
}
TEST(GKFaces, IsolatedDrop)
{
    Check m({cut(polygon({{0,0},{0x1p-32,0}},false))},1);
    EXPECT_TRUE(m.v.sides.empty());
    ASSERT_EQ(m.d.collapses.size(),1);
    EXPECT_EQ(m.d.collapses[0].sources.front().segment,0);
    ASSERT_EQ(m.v.vertices.size(),1);
    EXPECT_GE(m.v.vertices[0].links.size(),2);
}
TEST(GKFaces, CrossingCutter)
{
    Check m({fill({rectangle(0,0,10,10)}),cut(polygon({{-5,4},{15,4}},false))},3);
    EXPECT_NE(m.at({3,2},{1,0}),m.at({3,7},{1,0}));
}
TEST(GKFaces, InteriorCutter)
{
    Check m({fill({rectangle(0,0,10,10)}),cut(polygon({{2,4},{8,4}},false))},2);
    auto f=m.at({4,6},{1,0});
    ASSERT_TRUE(m.a);
    EXPECT_EQ(m.v.faces[f].walks.size(),2);
}
TEST(GKFaces, MixedRulesAndStackedWeights)
{
    auto p=rectangle(0,0,10,10),q=polygon({{0,0},{0,10},{10,10},{10,0}});
    Check m({fill({p,p},FillRule::EvenOdd),fill({p,p}),fill({p,q}),fill({p,p,p})},2);
    auto f=m.at({3,7},{2,2,0,3});
    ASSERT_TRUE(m.a);
    auto v=m.v.faces[f].covering;
    EXPECT_EQ((std::vector<size_t>{v.begin(),v.end()}),(std::vector<size_t>{1,3}));
}
TEST(GKFaces, SeededLabels)
{
    std::mt19937_64 rng(0x223face);
    uint64_t hash=0;
    for (int j=0;j<16;++j) {
        int x=int(rng()%10)+3,y=int(rng()%10)+3;
        Check m({fill({rectangle(0,0,16,16)}),fill({rectangle(x,y,16,16)})},4);
        ASSERT_TRUE(m.a);
        for (int i=0;i<48;++i) {
            int a=int(rng()%72)-5,b=int(rng()%72)-5;
            R::P p{R::Q(2*a+1)/4,R::Q(2*b+1)/4};
            Labels expected;
            for (auto [u,v]:{std::pair{0,0},std::pair{x,y}}) {
                auto z=R::polygon({{u,v},{u+16,v},{u+16,v+16},{u,v+16}},p);
                expected.push_back(z==R::Location::In);
            }
            auto f=m.at({a*.5+.25,b*.5+.25},expected);
            hash=(hash^f)*UINT64_C(1099511628211);
        }
    }
    std::cout<<"face digest "<<std::hex<<hash<<std::dec<<std::endl;
}
TEST(GKFaces, SeededRibbonMultiplicity)
{
    std::mt19937_64 rng(0x00cface);
    size_t comparisons=0;
    for (int j=0;j<10;++j) {
        int x=int(rng()%80),y=int(rng()%80),radius=int(rng()%15)+10;
        Check m({fill({circle(x,y,radius+4),circle(x,y,radius-4,true)})},3);
        ASSERT_TRUE(m.a);
        for (int i=0;i<48;++i) {
            int a=int(rng()%110)-55,b=int(rng()%110)-55;
            R::P p{R::Q(2*a+1)/4,R::Q(2*b+1)/4};
            auto result=R::circle({0,0},radius,p,4);
            ASSERT_TRUE(result.resolved && !result.side);
            m.at({x+.5*a+.25,y+.5*b+.25},{result.inside});
            ++comparisons;
        }
    }
    EXPECT_EQ(comparisons,480);
}

TEST(GKFaces, ConvexOrdersOnEmittedParts)
{
    // Isolate the same experiment as GKEvents. The cropped cover is
    // evidence for the contact only; use a full index for sampling.
    constexpr double eps=0x1p-20;
    for (double fraction:{.35,0.,-.375}) {
        CancelToken c;
        Work w({},c);
        double y=fraction*eps;
        InputSet in{{cut(polygon({{0,0},{1,0}},false)),
                     cut({{0,.25+y},{{{1,.25+y},Point(.5,-.25+y)}},false,{}})}};
        auto source=make_pieces(in,eps,w);
        ASSERT_TRUE(source);
        auto &p=*source.value;
        auto full=pair_cover(p,w);
        ASSERT_TRUE(full);
        auto initial=std::move(p.initial);
        p.initial.clear();
        for (unsigned j=0;j<2;++j)
            p.initial.push_back(*restrict_piece(p,{j,.5-.00078,.5+.00078},w).value);
        auto cv=pair_cover(p,w);
        ASSERT_TRUE(cv);
        auto runs=contacts(p,*cv.value,w);
        ASSERT_TRUE(runs);
        p.initial=std::move(initial);
        cv.value->index=std::move(full.value->index);
        auto v=vertices(p,*cv.value,*runs.value,w);
        ASSERT_TRUE(v);
        ASSERT_EQ(v.value->events.conditional.size(),1);
        auto b=bundles(in,p,*runs.value,*v.value,w);
        ASSERT_TRUE(b);
        auto e=emit(in,p,*v.value,*b.value,w,&*runs.value);
        ASSERT_TRUE(e);
        auto map=strict_map(*e.value,*v.value,*b.value,eps,w);
        ASSERT_TRUE(map)<<map.detail;
        Diagnostics d;
        auto check=[&]{ return label({in,p,*cv.value,*runs.value,*v.value,*b.value,*e.value,*map.value},d,w); };
        auto good=check();
        ASSERT_TRUE(good)<<fraction<<" "<<d.stage<<" "<<good.detail;
        EXPECT_EQ(good.value->cells.size(),fraction<0?2u:1u);
        runs.value->stretches.front().gap.side*=-1;
        auto bad=check();
        EXPECT_FALSE(bad);
        EXPECT_EQ(d.stage,"orders");
        EXPECT_NE(bad.detail.find("revoke"),std::string::npos);
        auto retry=certify(in,p,*cv.value,*runs.value,*v.value,*b.value,*e.value,*map.value,d,w);
        EXPECT_EQ(d.retries,1);
        EXPECT_TRUE(v.value->events.conditional.empty());
        EXPECT_FALSE(v.value->events.runs.empty());
        EXPECT_TRUE(retry)<<retry.detail;
    }
}

TEST(GKFaces, EmissionRollback)
{
    CancelToken token;
    auto in=std::make_shared<InputSet const>(InputSet{{fill({circle(0,0,5000),circle(10000,0,5000)})}});
    auto z=build_arrangement(in,{},{},token);
    ASSERT_TRUE(z.result)<<z.result.detail;
    EXPECT_EQ(z.diagnostics.retries,1);
    EXPECT_NE(z.diagnostics.predicate.find("emission: repair arithmetic"),std::string::npos);
    Limits l;
    l.intervals=z.diagnostics.work.intervals-1;
    auto stop=build_arrangement(in,{},l,token);
    EXPECT_EQ(stop.result.status,Status::LimitExceeded);
    EXPECT_FALSE(stop.result.value);
}

TEST(GKFaces, CancellationAndProbeLimit)
{
    auto in=std::make_shared<InputSet const>(InputSet{{fill({rectangle(0,0,10,10)})}});
    CancelToken c;
    Limits l; l.probes=0;
    auto a=build_arrangement(in,{},l,c);
    EXPECT_EQ(a.result.status,Status::LimitExceeded); EXPECT_FALSE(a.result.value);
    c.cancel();
    EXPECT_EQ(build_arrangement(in,{},{},c).result.status,Status::Cancelled);
}

TEST(GKMap, ShallowBarCut)
{
    // Seed 675 reduced to the two open commands at the bar.
    Subpath a{{6.64453125,0},{{{1.3549454544463231,.98442549578280414}}},false};
    Subpath b{{4,.52753906250000004},{{{-2,.52753906250000004}}},false};
    InputSet in{{cut(a),cut(b)}};
    CancelToken c;
    Work w({},c);
    auto p=make_pieces(in,0x1p-24,w);
    ASSERT_TRUE(p);
    auto cover=pair_cover(*p.value,w);
    ASSERT_TRUE(cover);
    auto bands=contacts(*p.value,*cover.value,w);
    ASSERT_TRUE(bands);
    auto strict=[&] {
        Vertices v;
        Bundles b;
        Emission e;
        StrictMap m;
        Diagnostics d;
        return construct(in,*p.value,*cover.value,*bands.value,v,b,e,m,d,w);
    };
    auto original=strict();
    EXPECT_EQ(original.status,Status::Unsupported);
    EXPECT_TRUE(original.detail.starts_with("D2 constant part"))<<original.detail;
    auto joined=regroup(*p.value,*cover.value,*bands.value,w);
    ASSERT_TRUE(joined && *joined.value);
    auto regrouped=strict();
    EXPECT_TRUE(regrouped)<<regrouped.detail;
    Check check({cut(a),cut(b)},1);
    ASSERT_TRUE(check.a);
    EXPECT_EQ(check.v.primitives.size(),4u);
    EXPECT_LE(check.d.perturbation,5*check.d.used_eps);
}
}
