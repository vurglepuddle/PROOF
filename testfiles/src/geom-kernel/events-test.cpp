// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/events.h"
#include "fixtures.h"
#include "reference.h"
#include <algorithm>
#include <iostream>

namespace {
using namespace Proof::GK;
constexpr double eps=0x1p-20;
Subpath line(double a,double b,double y=0) { return {{a,y},{{{b,y}}},false,{}}; }
Subpath vertical(double x) { return {{x,-1},{{{x,1}}},false,{}}; }
struct Scene {
    CancelToken token;
    Work w{{},token};
    Pieces p;
    Cover cv;
    Contacts c;
    void input(std::vector<Subpath> paths,bool cover=true) {
        auto a=make_pieces({{{std::move(paths),{},FillRule::NonZero,true,1}}},eps,w);
        ASSERT_TRUE(a) << a.detail;
        p=std::move(*a.value);
        if (cover) classify();
    }
    void classify() {
        auto b=pair_cover(p,w);
        ASSERT_TRUE(b) << b.detail;
        cv=std::move(*b.value);
        auto d=contacts(p,cv,w);
        ASSERT_TRUE(d) << d.detail;
        c=std::move(*d.value);
    }
    Result<Vertices> run(bool drop=false) { return vertices(p,cv,c,w,{drop}); }
};
size_t count(Vertices const &v,LinkKind k) {
    return std::count_if(v.events.links.begin(),v.events.links.end(),[&](auto &x){return x.kind==k;});
}

TEST(GKEvents, ClosedAnchorsAndInteriorCrossing)
{
    Scene f;
    f.input({GKTest::Fixtures::rectangle(0,0,1,1),vertical(.5)});
    auto r=f.run();
    ASSERT_TRUE(r) << r.detail;
    auto &v=*r.value;
    EXPECT_EQ(count(v,LinkKind::Anchor),4u);
    EXPECT_EQ(count(v,LinkKind::Joint),4u);
    EXPECT_EQ(count(v,LinkKind::X),2u);
    for (auto l:v.events.links) {
        EXPECT_EQ(v.vertex[l.a],v.vertex[l.b]);
        EXPECT_LE(l.residual,eps/64);
    }
    auto &last=v.nodes[v.vertex[v.events.order.back()]];
    EXPECT_TRUE(v.events.cuts[last.representative].anchor());
}

TEST(GKEvents, PropagateThenReuseAndBoundWork)
{
    Scene f;
    std::vector<Subpath> v;
    constexpr size_t n=6,k=127;
    for (size_t i=0;i<n;++i) v.push_back(i%2?line(128,0):line(0,128));
    for (size_t i=1;i<=k;++i) v.push_back(vertical(i));
    f.input(std::move(v));
    ASSERT_EQ(f.c.stretches.size(),15u);
    auto complete=f.run();
    ASSERT_TRUE(complete) << complete.detail;
    auto &all=*complete.value;
    EXPECT_EQ(all.events.inserted,0u);
    EXPECT_EQ(all.events.reused,k*n*(n-1));
    EXPECT_EQ(all.nodes.size(),2+3*k);
    // Isolate closure. Seed each crossing on the first member only.
    std::erase_if(f.c.cross,[&](size_t i){return f.cv.leaves[i].box.first.segment!=0;});
    auto z=f.run();
    ASSERT_TRUE(z) << z.detail;
    auto &r=*z.value;
    EXPECT_EQ(r.events.inserted,k*(n-1));
    EXPECT_EQ(count(r,LinkKind::B),k*n*(n-1));
    EXPECT_EQ(all.nodes.size(),r.nodes.size());
    for (auto &run:r.events.runs) EXPECT_EQ(run.ties.size(),k+2);
    uint64_t h=0;
    for (auto i:r.events.order) {
        auto a=r.events.cuts[i].at;
        GKTest::hash(h,Interval(a.t));
        GKTest::hash(h,Interval(double(r.vertex[i])));
    }
    std::cout<<"closure digest "<<std::hex<<h<<std::dec<<" work (both)="<<f.w.counts().closure
             <<" inserted="<<r.events.inserted<<" reused="<<r.events.reused<<'\n';
    Limits low;
    low.closure=50;
    Work limited(low,f.token);
    auto fail=vertices(f.p,f.cv,f.c,limited);
    EXPECT_EQ(fail.status,Status::LimitExceeded);
    EXPECT_FALSE(fail.value);
    EXPECT_EQ(limited.counts().closure,50u);
    for (auto field:{"closure work","path ","command ","parameter ","page ("})
        EXPECT_NE(fail.detail.find(field),std::string::npos) << fail.detail;
    f.token.cancel();
    EXPECT_EQ(f.run().status,Status::Cancelled);
}

TEST(GKEvents, ClosePartnersMustPassEveryCheck)
{
    for (double d:{eps/128,eps/8}) {
        Scene f;
        // Away from the Newton start at .5, so the two X witnesses differ.
        f.input({line(0,1),line(0,1),vertical(.375),vertical(.375+d)});
        // Keep only the two X links on A and the A/B stretch.
        std::erase_if(f.c.cross,[&](size_t i){return f.cv.leaves[i].box.first.segment!=0;});
        std::erase_if(f.c.stretches,[](auto &s){return s.map->a.segment!=0;});
        auto z=f.run();
        if (d>eps/64) {
            EXPECT_EQ(z.status,Status::Unsupported);
            EXPECT_NE(z.detail.find("spacing"),std::string::npos);
            auto resolved=f.run(true);
            ASSERT_TRUE(resolved) << resolved.detail;
            EXPECT_EQ(resolved.value->events.close.size(),1u);
            EXPECT_EQ(resolved.value->dropped.size(),2u);
        } else {
            ASSERT_TRUE(z) << z.detail;
            EXPECT_EQ(z.value->events.inserted,1u);
            EXPECT_EQ(z.value->events.reused,2u);
            auto contracted=f.run(true);
            ASSERT_TRUE(contracted);
            ASSERT_EQ(contracted.value->dropped.size(),1u);
            EXPECT_LE(contracted.value->dropped.front().radius,2*eps);
        }
    }
}

TEST(GKEvents, PartnersAcrossJointAndSeam)
{
    for (bool seam:{false,true}) {
        Scene f;
        double d=eps/8;
        Subpath target=seam?Subpath{{0,0},{{{1,0}},{{-1,0}},{{0,0}}},true,{}}
                           :Subpath{{-1,0},{{{0,0}},{{1,0}}},false,{}};
        f.input({line(-1,0),line(0,1),target,vertical(-d),vertical(d)},false);
        for (size_t i:{0u,1u}) {
            Stretch s{};
            s.map=*Detail::connector({i,0,1},{seam?(i?2u:4u):2+i,0,1},0,f.w).value;
            f.c.stretches.push_back(s);
            f.cv.leaves.push_back({{{i},{(seam?5u:4u)+i}},Interval(0,2),Cross{i?d:1-d,.5,0,1}});
            f.c.cross.push_back(i);
        }
        auto no=f.run();
        EXPECT_EQ(no.status,Status::Unsupported);
        EXPECT_NE(no.detail.find("spacing"),std::string::npos);
        auto yes=f.run(true);
        ASSERT_TRUE(yes) << yes.detail;
        EXPECT_EQ(yes.value->events.close.size(),2u);
        EXPECT_EQ(yes.value->dropped.size(),4u);
    }
}

TEST(GKEvents, ConditionalEvidenceCanBeRevoked)
{
    for (double h:{.35,0.,-.375}) {
        Scene f;
        f.input({line(0,1),{{0,.25+h*eps},{{{1,.25+h*eps},Point(.5,-.25+h*eps)}},false,{}}},false);
        f.p.initial.clear();
        for (unsigned j=0;j<2;++j)
            f.p.initial.push_back(*restrict_piece(f.p,{j,.5-.00078,.5+.00078},f.w).value);
        f.classify();
        auto z=f.run();
        ASSERT_TRUE(z) << z.detail;
        EXPECT_EQ(count(*z.value,LinkKind::T),h==0?1u:0u);
        EXPECT_EQ(count(*z.value,LinkKind::R),h<0?2u:0u);
        EXPECT_EQ(z.value->events.conditional,std::vector<size_t>{0});
        EXPECT_TRUE(z.value->events.runs.empty());
        auto retry=vertices(f.p,f.cv,f.c,f.w,{false,z.value->events.conditional});
        ASSERT_TRUE(retry) << retry.detail;
        EXPECT_EQ(count(*retry.value,LinkKind::S),2u);
        EXPECT_EQ(retry.value->events.runs.size(),1u);
        EXPECT_TRUE(retry.value->events.conditional.empty());
    }
}

TEST(GKEvents, DiameterNotTransitive)
{
    for (int n:{3,4}) {
        Scene f;
        std::vector<Subpath> v;
        for (int j=0;j<n;++j) v.push_back(line(0,1,j*eps));
        f.input(std::move(v),false);
        for (int j=1;j<n;++j) {
            Stretch s{};
            s.map=*correspondence({{size_t(j-1)},{size_t(j)},false,false,Pairing::Affine,{1,0},eps},f.w).value;
            f.c.stretches.push_back(s);
        }
        auto z=f.run();
        if (n==3) {
            ASSERT_TRUE(z);
            EXPECT_EQ(z.value->nodes.size(),2u);
            EXPECT_EQ(z.value->nodes[0].diameter,2*eps);
        } else {
            EXPECT_EQ(z.status,Status::Unsupported);
            EXPECT_NE(z.detail.find("degenerate cluster"),std::string::npos);
            EXPECT_FALSE(z.value);
        }
    }
}

TEST(GKEvents, DropRechecksOldHullAndPreservesLoop)
{
    Scene f;
    // The third command's control is 2.20 eps from the proposed new anchor
    // even though every pair of event positions is within the diameter cap.
    f.input({line(1.75*eps,1),line(eps,1),{{0,0},{{{.125*eps,0},Point(-.45*eps,0)},
             {{.25*eps,0}}},false,{}},{{0,0},{{{0,0},Point(.25*eps,0)}},true,{}}},false);
    for (size_t i:{0,1}) {
        Stretch s{};
        s.short_pair=true;
        s.contact=Contact::End;
        s.map=*Detail::connector({i,0,eps/16},i?Traversal{3,1,.99}:Traversal{1,0,eps/16},eps,f.w).value;
        f.c.stretches.push_back(s);
    }
    auto z=f.run(true);
    ASSERT_TRUE(z) << z.detail;
    ASSERT_EQ(z.value->dropped.size(),1u);
    auto d=z.value->dropped.front();
    EXPECT_EQ(z.value->events.cuts[d.first].at.segment,2u);
    EXPECT_NEAR(d.radius,.45*eps,1e-20);
    EXPECT_TRUE(f.run(false).value->dropped.empty());
}

TEST(GKEvents, PermutedClasses)
{
    std::vector<Subpath> paths{line(0,1),line(1,0),vertical(.25),vertical(.75)};
    using Key=std::pair<int,double>;
    std::vector<std::vector<Key>> reference;
    std::vector<int> order{0,1,2,3};
    do {
        Scene f;
        std::vector<Subpath> v;
        for (auto i:order) v.push_back(paths[i]);
        f.input(std::move(v));
        auto z=f.run();
        ASSERT_TRUE(z) << z.detail;
        std::vector<std::vector<Key>> classes(z.value->nodes.size());
        for (size_t i:z.value->events.order) {
            auto a=z.value->events.cuts[i].at;
            classes[z.value->vertex[i]].emplace_back(order[a.segment],a.t);
        }
        for (auto &c:classes) std::sort(c.begin(),c.end());
        std::sort(classes.begin(),classes.end());
        if (reference.empty()) reference=classes;
        EXPECT_EQ(classes,reference);
    } while (std::next_permutation(order.begin(),order.end()));
}
}
