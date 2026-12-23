// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/bundles.h"
#include "fixtures.h"
#include "reference.h"
#include <algorithm>
#include <iostream>

namespace {
using namespace Proof::GK;
constexpr double eps=0x1p-20;
Subpath line(double x,double y,double h=0) { return {{x,h},{{{y,h}}},false,{}}; }
struct Scene {
    CancelToken token;
    Work w{{},token};
    InputSet in;
    Pieces p;
    Cover cover;
    Contacts contacts;
    Vertices v;
    void start(std::vector<Subpath> paths,bool automatic=true) {
        in.operands.push_back({std::move(paths),{},FillRule::NonZero,true,11});
        auto z=make_pieces(in,eps,w);
        ASSERT_TRUE(z);
        p=std::move(*z.value);
        if (automatic) {
            auto c=pair_cover(p,w);
            ASSERT_TRUE(c) << c.detail;
            cover=std::move(*c.value);
            auto r=Proof::GK::contacts(p,cover,w);
            ASSERT_TRUE(r) << r.detail;
            contacts=std::move(*r.value);
        }
    }
    void add(Relation m) {
        Stretch s{};
        s.map=std::move(m);
        contacts.stretches.push_back(std::move(s));
    }
    Result<Bundles> finish() {
        auto q=vertices(p,cover,contacts,w);
        if (!q) return Result<Bundles>::failure(q.status,q.detail);
        v=std::move(*q.value);
        return bundles(in,p,contacts,v,w);
    }
};

TEST(GKBundles, ReversedPartialAndCutter)
{
    Scene f;
    f.start({line(0,4),line(3,1)});
    auto r=f.finish();
    ASSERT_TRUE(r) << r.detail;
    auto &b=*r.value;
    ASSERT_EQ(b.edges.size(),3u);
    auto &e=b.edges[1];
    EXPECT_EQ(e.end-e.begin,2u);
    EXPECT_EQ(b.weights[e.weights_begin].winding,0);
    auto &s=b.members[e.begin].source;
    EXPECT_EQ(s.t0,.25); EXPECT_EQ(s.t1,.75);
    EXPECT_FALSE(s.reversed);
    auto &u=b.members[e.begin+1].source;
    EXPECT_TRUE(u.reversed);
    EXPECT_TRUE(source_range(f.p,s,Interval(.25),false,f.w).value->contains(.375));
    EXPECT_TRUE(source_range(f.p,u,Interval(.25),false,f.w).value->contains(.75));
    EXPECT_TRUE(source_range(f.p,u,Interval(.75),true,f.w).value->contains(.25));
    EXPECT_FALSE(source_range(f.p,u,Interval(2),true,f.w));
}

TEST(GKBundles, ThreeOverlapsAndCrossing)
{
    Scene f;
    f.start({line(0,4),line(4,0),line(1,3),{{2,-1},{{{2,1}}},false,{}}});
    auto r=f.finish();
    ASSERT_TRUE(r) << r.detail;
    auto &b=*r.value;
    EXPECT_EQ(b.edges.size(),6u);
    size_t three=0;
    uint64_t digest=0;
    for (auto &e:b.edges) {
        EXPECT_LE(e.spread,2*eps);
        if (e.end-e.begin==3) ++three;
        for (size_t i=e.begin;i<e.end;++i) {
            auto &m=b.members[i];
            EXPECT_EQ(f.v.vertex[m.first],f.v.vertex[b.members[e.begin].first]);
            EXPECT_EQ(f.v.vertex[m.last],f.v.vertex[b.members[e.begin].last]);
            if (i==e.begin) EXPECT_FALSE(m.source.map);
            auto interval=source_range(f.p,m.source,Interval(.25),false,f.w);
            ASSERT_TRUE(interval);
            GKTest::hash(digest,*interval.value);
            auto back=source_range(f.p,m.source,*interval.value,true,f.w);
            ASSERT_TRUE(back);
            EXPECT_TRUE(back.value->contains(.25));
        }
    }
    EXPECT_EQ(three,2u);
    std::cout<<"bundle digest "<<std::hex<<digest<<std::dec<<'\n';
}

TEST(GKBundles, WindingByOperandAndZeroWeight)
{
    Scene f;
    auto a=GKTest::Fixtures::rectangle(0,0,2,2);
    auto b=GKTest::Fixtures::polygon({{0,0},{0,2},{2,2},{2,0}});
    f.in.operands.push_back({{a,b},{},FillRule::NonZero,false,2});
    f.in.operands.push_back({{b,b},{},FillRule::EvenOdd,false,2});
    f.start({a});
    auto r=f.finish();
    ASSERT_TRUE(r) << r.detail;
    auto &z=*r.value;
    ASSERT_EQ(z.edges.size(),4u);
    for (auto &e:z.edges) {
        ASSERT_EQ(e.end-e.begin,5u);
        EXPECT_EQ(z.members[e.begin].source.operand,0u);
        ASSERT_EQ(e.weights_end-e.weights_begin,3u);
        EXPECT_EQ(z.weights[e.weights_begin].winding,0);
        EXPECT_EQ(z.weights[e.weights_begin+1].winding,-2);
        EXPECT_EQ(z.weights[e.weights_begin+2].winding,0);
    }
}

TEST(GKBundles, OneClockOrRefusal)
{
    for (bool conflicting:{false,true}) {
        Scene f;
        f.start({line(0,1),line(0,1),line(0,1)},false);
        f.add(*Detail::connector({0,0,1},{1,0,1},0,f.w).value);
        f.add(*Detail::connector({1,0,1},{2,0,1},0,f.w).value);
        if (conflicting) {
            // Each map alone stays inside epsilon. The diagonal of the
            // triangle cannot send .5 both to .5 and to .5 + epsilon/8.
            double q=.5+eps/8;
            auto a=Detail::connector({0,0,.5},{2,0,q},eps/8,f.w);
            auto b=Detail::connector({0,.5,1},{2,q,1},eps/8,f.w);
            f.add(*concatenate(*a.value,*b.value,f.w).value);
        }
        auto r=f.finish();
        if (conflicting) {
            EXPECT_EQ(r.status,Status::Unsupported);
            EXPECT_NE(r.detail.find("cycle agreement"),std::string::npos) << r.detail;
            EXPECT_FALSE(r.value);
        } else {
            ASSERT_TRUE(r);
            EXPECT_EQ(r.value->edges.size(),1u);
            auto &s=r.value->members[2].source;
            EXPECT_EQ(s.map->form,Correspondence::Form::Composed);
            EXPECT_TRUE(source_range(f.p,s,Interval(.5),false,f.w).value->contains(.5));
        }
    }
}

TEST(GKBundles, OverwideDespiteTiedEnds)
{
    Scene f;
    std::vector<Subpath> paths;
    for (int i=0;i<7;++i) paths.push_back({{0,0},{{{1,0},Point(.5,i*.875*eps)}},false,{}});
    f.start(std::move(paths),false);
    for (size_t i=0;i<6;++i) f.add(*Detail::connector({i,0,1},{i+1,0,1},.875*eps,f.w).value);
    auto r=f.finish();
    EXPECT_EQ(r.status,Status::Unsupported);
    EXPECT_NE(r.detail.find("spread"),std::string::npos) << r.detail;
    EXPECT_FALSE(r.value);
}

TEST(GKBundles, InteriorPauseStaysOnMap)
{
    Scene f;
    f.start({line(0,1),line(0,1),{{.5,-1},{{{.5,1}}},false,{}}},false);
    auto d=eps/16;
    auto a=Detail::connector({0,0,.5},{1,0,.5},0,f.w);
    auto b=Detail::connector({0,.5,.5},{1,.5,.5+d},d,f.w);
    auto c=Detail::connector({0,.5,1},{1,.5+d,1},d,f.w);
    auto ab=concatenate(*a.value,*b.value,f.w);
    f.add(*concatenate(*ab.value,*c.value,f.w).value);
    auto r=f.finish();
    ASSERT_TRUE(r) << r.detail;
    auto &s=r.value->members[1].source;
    auto full=source_range(f.p,s,Interval(.5),false,f.w);
    ASSERT_TRUE(full);
    EXPECT_TRUE(full.value->contains(.5) && full.value->contains(.5+d));
    auto back=source_range(f.p,s,Interval(.5+d/2),true,f.w);
    ASSERT_TRUE(back);
    EXPECT_TRUE(back.value->contains(.5));
    auto transpose=transpose_map(s.map,f.w);
    EXPECT_TRUE(mapped(f.p,*transpose.value,Interval(.5),true,f.w).value->contains(.5+d));
    // Seed an event exactly where the first member pauses. Closure
    // splits there, leaving the complete pause on the second interval.
    f.cover.leaves.push_back({{{0},{2}},Interval(0,2),Cross{.5,.5,0,1}});
    f.contacts.cross.push_back(0);
    auto split=f.finish();
    ASSERT_TRUE(split) << split.detail;
    ASSERT_EQ(split.value->edges.size(),4u);
    auto &right=split.value->members[split.value->edges[1].end-1].source;
    auto y=source_range(f.p,right,Interval(0),false,f.w);
    ASSERT_TRUE(y);
    EXPECT_TRUE(y.value->contains(.5) && y.value->contains(.5+d));
    EXPECT_TRUE(source_range(f.p,right,Interval(.5+d/2),true,f.w).value->contains(0));
}

TEST(GKBundles, ProjectionAndFullRootBrackets)
{
    Scene f;
    f.start({line(0,1),{{0,0},{{{1,0},Point(0,0)}},false,{}}});
    auto r=f.finish();
    ASSERT_TRUE(r) << r.detail;
    auto &s=r.value->members[1].source;
    auto t=source_range(f.p,s,Interval(.25),false,f.w);
    ASSERT_TRUE(t);
    EXPECT_TRUE(t.value->contains(.5));
    EXPECT_LT(t.value->width(),1e-12);
    EXPECT_TRUE(source_range(f.p,s,Interval(.5),true,f.w).value->contains(.25));
    // Generator storage only. Check retained uncertainty, not a fit claim.
    GeneratorBlock g{GeneratorBlock::Kind::Foot,{},eps/16,eps/32};
    g.knots={{{0,0},{0,0}},{{.25,.25},{.2,.3}},{{.5,.5},{.4,.6}},
             {{.75,.75},{.7,.8}},{{1,1},{1,1}}};
    auto table=Detail::retain_brackets({0,0,1},{1,0,1},eps,g,f.w);
    ASSERT_TRUE(table);
    auto ref=s;
    ref.map=*table.value;
    auto q=source_range(f.p,ref,Interval(.5),false,f.w);
    ASSERT_TRUE(q);
    EXPECT_TRUE(q.value->contains(.4) && q.value->contains(.6));
    auto y=source_range(f.p,ref,Interval(.4,.6),true,f.w);
    ASSERT_TRUE(y);
    EXPECT_TRUE(y.value->contains(.5));
    EXPECT_EQ(ref.map->block->knots.size(),5u);
}

TEST(GKBundles, RoundedProjectionCutAndEndChecks)
{
    Scene f;
    f.start({line(0,1),{{0,0},{{{1,0},Point(0,0)}},false,{}},
             {{.3,-1},{{{.3,1}}},false,{}}},false);
    f.add(*correspondence({{0},{1},false,false,Pairing::Projection,{1,0},0},f.w).value);
    f.cover.leaves.push_back({{{0},{2}},Interval(0,2),Cross{.3,.5,0,1}});
    f.contacts.cross.push_back(0);
    auto r=f.finish();
    ASSERT_TRUE(r) << r.detail;
    EXPECT_EQ(f.v.events.inserted,1u);
    ASSERT_EQ(r.value->proofs.size(),2u);
    for (auto &proof:r.value->proofs) {
        EXPECT_LE(proof.map->tube,eps/32);
        EXPECT_EQ(proof.map->form,Correspondence::Form::Projected);
    }
    auto i=f.v.events.runs.front().ties.front().a;
    f.v.vertex[i]=f.v.nodes.size();
    auto bad=bundles(f.in,f.p,f.contacts,f.v,f.w);
    EXPECT_EQ(bad.status,Status::Unsupported);
    EXPECT_NE(bad.detail.find("untied"),std::string::npos);
}

TEST(GKBundles, ShortRestrictionWithDisjointProjections)
{
    Scene f;
    f.start({line(0,1),line(0,1)},false);
    auto m=correspondence({{0},{1},false,false,Pairing::Projection,{1,0},0},f.w);
    double d=eps/256;
    // A finishes before B starts. Each moves while the other pauses.
    auto z=Detail::atomic_map(f.p,*m.value,{0,0,d},{1,2*d,3*d},f.w);
    ASSERT_TRUE(z);
    EXPECT_LE(z->tube,eps/32);
    auto end=mapped(f.p,z,Interval(d),false,f.w);
    auto start=mapped(f.p,z,Interval(2*d),true,f.w);
    ASSERT_TRUE(end && start);
    EXPECT_TRUE(end.value->contains(2*d) && end.value->contains(3*d));
    EXPECT_TRUE(start.value->contains(0) && start.value->contains(d));
}
}
