// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/stretches.h"
#include "fixtures.h"
#include "reference.h"

namespace {
using namespace Proof::GK;
namespace F=GKTest::Fixtures;
constexpr double eps=0x1p-20;
Subpath line(double a,double b,double y=0) { return F::polygon({{a,y},{b,y}},false); }
Pieces input(std::vector<Subpath> paths,Work &w)
{
    return std::move(*make_pieces({{{std::move(paths),{},FillRule::NonZero,true,1}}},eps,w).value);
}
TEST(GKMaps, SharedQuadraticWithSecondRoot)
{
    // g(x)=x(x-h). A positive lower bound beyond an unresolved
    // zone is not a proof that the common end is the only root.
    for (double h:{0.,eps/32,eps/4}) {
        CancelToken c;
        Work w({},c);
        Subpath q{{0,0},{{{1,1-h},Point(.5,-h/2)}},false,{}};
        InputSet in{{{{line(0,1),q},{},FillRule::NonZero,true,1}}};
        auto p=make_pieces(in,eps,w);
        ASSERT_TRUE(p);
        auto cover=pair_cover(*p.value,w);
        ASSERT_TRUE(cover);
        auto runs=contacts(*p.value,*cover.value,w);
        ASSERT_TRUE(runs);
        ASSERT_TRUE(source_seams(in,*p.value,*runs.value,w));
        bool fan=false;
        for (auto &s:runs.value->stretches) if (s.gap.decision==Gap::Decision::Fan) {
            fan=true;
            EXPECT_TRUE(s.gap.minimum.contains(-h*h/4));
            EXPECT_LE(s.gap.links[0].residual,eps/16);
        }
        if (h==0) EXPECT_TRUE(fan);
        if (h>eps/16) EXPECT_FALSE(fan);
    }
}

TEST(GKMaps, ProjectBothWaysAndCompose)
{
    CancelToken c;
    Work w({},c);
    Subpath quad{{0,0},{{{1,0},Point(0,0)}},false,{}};
    auto p=input({line(0,1),quad,line(1,0)},w);
    auto cover=pair_cover(p,w);
    ASSERT_TRUE(cover);
    auto runs=contacts(p,*cover.value,w);
    ASSERT_TRUE(runs);
    auto const &v=runs.value->stretches;
    ASSERT_EQ(v.size(),3u);
    auto a=v[0].map,b=v[2].map;
    auto u=mapped(p,a,Interval(.25),false,w);
    ASSERT_TRUE(u); EXPECT_TRUE(u.value->contains(.5)); EXPECT_LT(u.value->width(),1e-12);
    EXPECT_TRUE(mapped(p,a,Interval(.5),true,w).value->contains(.25));
    auto r=compose(a,b,w);
    ASSERT_TRUE(r);
    EXPECT_TRUE(mapped(p,*r.value,Interval(.25),false,w).value->contains(.75));
    auto back=reverse_map(*r.value,w);
    ASSERT_TRUE(back);
    EXPECT_TRUE(mapped(p,*back.value,Interval(.75),true,w).value->contains(.25));
    EXPECT_FALSE(compose(b,a,w));
    EXPECT_FALSE(mapped(p,a,Interval(-.1),false,w));
    EXPECT_FALSE(restrict_map(p,a,{0,0,.25},{1,0,.25},w));
    EXPECT_TRUE(restrict_map(p,a,{0,0,.25},{1,0,.5},w));
    auto linear=v[1].map;
    auto left=restrict_map(p,linear,{0,0,.5},{2,1,.5},w);
    auto right=restrict_map(p,linear,{0,.5,1},{2,.5,0},w);
    ASSERT_TRUE(left && right);
    EXPECT_TRUE(concatenate(*left.value,*right.value,w));
    EXPECT_FALSE(concatenate(*right.value,*left.value,w));
    EXPECT_FALSE(restrict_map(p,linear,{0,0,.5},{2,1,.51},w));
    c.cancel();
    EXPECT_EQ(mapped(p,a,Interval(.5),false,w).status,Status::Cancelled);
}

TEST(GKMaps, PauseAndMultipleBlocks)
{
    CancelToken c;
    Work w({},c);
    auto p=input({line(0,1),line(0,1)},w);
    // A pauses at 0 while B moves a positive distance. Both image and
    // preimage must include the entire corresponding traversal.
    auto a=Detail::connector({0,0,0},{1,0,eps/16},eps/16,w);
    auto b=Detail::connector({0,0,1},{1,eps/16,1},eps/16,w);
    auto ab=concatenate(*a.value,*b.value,w);
    ASSERT_TRUE(ab);
    auto pause=mapped(p,*ab.value,Interval(0),false,w);
    ASSERT_TRUE(pause);
    EXPECT_TRUE(pause.value->contains(0) && pause.value->contains(eps/16));
    EXPECT_TRUE(mapped(p,*ab.value,Interval(eps/32),true,w).value->contains(0));
    p.initial.clear();
    for (unsigned j=0;j<2;++j) for (int i=0;i<80;++i)
        p.initial.push_back(*restrict_piece(p,{j,i/80.,(i+1)/80.},w).value);
    auto cv=pair_cover(p,w);
    ASSERT_TRUE(cv);
    std::erase_if(cv.value->leaves,[](Terminal const &t) {
        return t.box.first.segment==t.box.second.segment || t.box.first.a!=t.box.second.a;
    });
    auto runs=contacts(p,*cv.value,w);
    ASSERT_TRUE(runs);
    ASSERT_EQ(runs.value->stretches.size(),1u);
    EXPECT_EQ(runs.value->stretches.front().end,80u);
    EXPECT_LE(runs.value->stretches.front().map->depth,8u);
    size_t count=0;
    for (auto const &s:runs.value->stretches) {
        count+=s.end-s.begin;
        EXPECT_LE(s.map->tube,9*eps/8);
    }
    EXPECT_EQ(count,runs.value->near.size());
}

TEST(GKMaps, HeldProjectionAndReverse)
{
    CancelToken c;
    Work w({},c);
    auto p=input({line(0,1),line(eps/4,1-eps/4)},w);
    auto m=correspondence({{0},{1},false,false,Pairing::Projection,{1,0},eps/4},w);
    ASSERT_TRUE(m);
    for (double endpoint:{0.,1.}) {
        auto r=mapped(p,*m.value,Interval(endpoint),true,w);
        ASSERT_TRUE(r);
        EXPECT_TRUE(r.value->contains(endpoint));
        EXPECT_TRUE(r.value->contains(endpoint==0?eps/4:1-eps/4));
        EXPECT_LE(r.value->width(),eps/4+1e-13);
    }
    auto v=reverse_map(*m.value,w);
    ASSERT_TRUE(v);
    EXPECT_TRUE(mapped(p,*v.value,Interval(1),true,w).value->contains(1-eps/4));
}

TEST(GKMaps, CertifiedConnector)
{
    CancelToken c;
    Work w({},c);
    auto p=input({line(0,1),line(0,1)},w);
    auto run=[&](double gap) {
        p.initial.clear();
        for (unsigned j=0;j<2;++j) {
            p.initial.push_back(*restrict_piece(p,{j,0,.5-gap},w).value);
            p.initial.push_back(*restrict_piece(p,{j,.5,1},w).value);
        }
        auto cv=pair_cover(p,w);
        EXPECT_TRUE(cv);
        // Only the two corresponding boxes are under test.
        std::erase_if(cv.value->leaves,[](Terminal const &t) {
            return t.box.first.segment==t.box.second.segment || t.box.first.a!=t.box.second.a;
        });
        return contacts(p,*cv.value,w);
    };
    auto joined=run(eps/32);
    ASSERT_TRUE(joined);
    ASSERT_EQ(joined.value->stretches.size(),1u);
    auto const &s=joined.value->stretches.front();
    EXPECT_TRUE(s.entry.path_end && s.exit.path_end);
    EXPECT_EQ(s.contact,Contact::Bundle);
    EXPECT_TRUE(mapped(p,s.map,Interval(.5-eps/64),false,w).value->contains(.5-eps/64));
    auto split=run(eps/8);
    ASSERT_TRUE(split);
    EXPECT_EQ(split.value->stretches.size(),2u);
}

TEST(GKMaps, PreserveBracketsAndMargins)
{
    CancelToken c;
    Work w({},c);
    Pieces p;
    GeneratorBlock v{GeneratorBlock::Kind::Foot,{},eps/16,eps/32};
    for (int i=0;i<=64;++i) {
        double t=i/64.;
        v.knots.push_back({Interval(t),i==0 || i==64?Interval(t):Interval(t*t-eps,t*t+eps)});
    }
    auto m=Detail::retain_brackets({0,0,1},{1,0,1},eps,v,w);
    ASSERT_TRUE(m);
    EXPECT_EQ((*m.value)->block->last_margin,eps/32);
    EXPECT_TRUE(mapped(p,*m.value,Interval(.5),false,w).value->contains(.25));
    EXPECT_TRUE(mapped(p,*m.value,Interval(.25),true,w).value->contains(.5));
    v.knots[2].y=Interval(1.);
    EXPECT_FALSE(Detail::retain_brackets({0,0,1},{1,0,1},eps,v,w));
    v.knots.push_back(v.knots.back());
    EXPECT_EQ(Detail::retain_brackets({0,0,1},{1,0,1},eps,v,w).status,Status::LimitExceeded);
}

TEST(GKMaps, ConvexGap)
{
    CancelToken c;
    Work w({},c);
    // x=t, y=(t-.5)^2+h. The matching source subranges have width .00156.
    for (double fraction:{.35,0.,-.375}) {
        double h=fraction*eps;
        Subpath q{{0,.25+h},{{{1,.25+h},Point(.5,-.25+h)}},false,{}};
        auto p=input({line(0,1),q},w);
        p.initial.clear();
        double dx=.00078;
        for (unsigned j=0;j<2;++j)
            p.initial.push_back(*restrict_piece(p,{j,.5-dx,.5+dx},w).value);
        auto cv=pair_cover(p,w);
        ASSERT_TRUE(cv);
        auto runs=contacts(p,*cv.value,w);
        ASSERT_TRUE(runs) << runs.detail;
        auto const &v=runs.value->stretches;
        ASSERT_EQ(v.size(),1u) << fraction;
        auto const &s=v.front();
        EXPECT_EQ(s.entry.side,1); EXPECT_EQ(s.exit.side,1);
        EXPECT_TRUE(s.gap.minimum.contains(h)) << fraction;
        EXPECT_GT(s.gap.curvature_lower,1.99);
        if (h>0) EXPECT_EQ(s.contact,Contact::Distinct);
        else if (!h) {
            EXPECT_EQ(s.contact,Contact::Touch);
            EXPECT_LE(s.gap.links[0].residual,eps/2);
        } else {
            ASSERT_EQ(s.contact,Contact::TwoRoots);
            for (int j:{0,1}) {
                auto z=s.gap.links[j];
                EXPECT_TRUE(z.root.contains(.5+(j?1:-1)*std::sqrt(-h)));
                EXPECT_LE(z.root.width(),eps/16);
                EXPECT_LE(z.residual,eps/16);
            }
        }
    }
}
} // namespace
