// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/strict-map.h"
#include "fixtures.h"
#include "reference.h"
#include <algorithm>
#include <iostream>

namespace {
using namespace Proof::GK;
using GKTest::MP;
using Cubic=std::array<Point,2>;
constexpr double eps=0x1p-24;

// Provide the exact post-emission graph, independently of splitting,
// welding, fitting and overlap classification. No proximity is declared.
struct Scene {
    Vertices v;
    Bundles b;
    Emission e;
    CancelToken token;
    Scene() { e.begin.push_back(0); e.magnitude=4096; }
    size_t vertex(Point a) {
        for (size_t i=0;i<v.nodes.size();++i) if (v.nodes[i].position==a) return i;
        size_t i=v.nodes.size();
        v.vertex.push_back(i);
        v.nodes.push_back({i,a,0,0});
        return i;
    }
    void add(Point a,Command z,bool split=false) {
        size_t i=b.edges.size();
        if (split) {
            --i;
            e.begin.pop_back();
            // This synthetic scene has no other edge at the join.
            v.nodes.pop_back();
            v.vertex.pop_back();
            b.members[i].last=vertex(z.end);
        } else {
            b.members.push_back({vertex(a),vertex(z.end),{}});
            b.edges.push_back({i,i+1,0,0,0});
        }
        Emitted g{{a,z},i,{0,1},{},false,{}};
        if (auto c=std::get_if<ArcTo>(&z.controls)) {
            auto arc=decode_arc({a,z.end,c->rx,c->ry,c->degrees,c->large_arc,c->sweep,{}},eps);
            ASSERT_TRUE(arc) << arc.detail;
            g.arc=e.arcs.size();
            e.arcs.push_back({*arc.value,*arc.value});
        }
        e.parts.push_back(g);
        e.begin.push_back(e.parts.size());
    }
    Result<StrictMap> check(Limits limits={}) {
        Work w(limits,token);
        return strict_map(e,v,b,eps,w);
    }
};

TEST(GKDisks, AllIntrudersAndCrossing)
{
    // Two parallel lines go through the origin disk without hitting
    // the ray. The last two parts cross far from any disk.
    Scene s;
    s.add({0,0},{{4,0}});
    double u=eps/256;
    s.add({-2*u,-2},{{-2*u,2}});
    s.add({-u,-1},{{-u,1}});
    s.add({9,-2},{{9,2}});
    s.add({8,0},{{10,0}});
    for (bool backwards:{false,true}) {
        Work w({},s.token);
        StrictFaults bad;
        bad.backwards=backwards;
        auto proof=strict_map(s.e,s.v,s.b,eps,w,&bad);
        ASSERT_FALSE(proof);
        ASSERT_EQ(bad.parts.size(),5u);
        ASSERT_FALSE(bad.vertices.empty());
        EXPECT_TRUE(bad.vertices[0]);
        EXPECT_FALSE(bad.parts[0]);
        for (auto i:{1,2,3,4}) EXPECT_TRUE(bad.parts[i])<<i;
    }
}

TEST(GKDisks, OppositeAndWrappedCluster)
{
    Scene s;
    s.add({0,0},{{3,1},Point(1.5,0)});
    s.add({0,0},{{3,-1},Point(1.5,0)});
    s.add({0,0},{{-1,0}});
    s.add({0,0},{{0,4}});
    auto result=s.check();
    ASSERT_TRUE(result) << result.detail;
    auto &d=result.value->disks;
    auto o=d.rotation.begin()+d.nodes[0].first;
    auto i=std::find(o,o+4,2)-o;
    EXPECT_EQ(o[(i+1)%4],0u);
    EXPECT_EQ(o[(i+2)%4],6u);
    EXPECT_EQ(o[(i+3)%4],4u);
    ASSERT_EQ(d.proofs.size(),1u);
    EXPECT_TRUE(d.proofs[0].identity);
    EXPECT_EQ(d.proofs[0].earlier,2u);
    EXPECT_LT(d.proofs[0].lower_curve.hi,d.proofs[0].upper_curve.lo);
}

TEST(GKDisks, EqualCurvatureAndLargeClusterRefuse)
{
    Scene s;
    for (int j:{1,2}) s.add({0,0},{{3,double(j)},Cubic{{{1,0},{2,1}}}});
    auto r=s.check();
    ASSERT_FALSE(r);
    EXPECT_NE(r.detail.find("D6"),std::string::npos) << r.detail;
    Scene many;
    for (int j=1;j<=9;++j) many.add({0,0},{{3,double(j)},Point(1.5,0)});
    auto m=many.check();
    ASSERT_FALSE(m);
    EXPECT_NE(m.detail.find("eight"),std::string::npos) << m.detail;
}

TEST(GKDisks, ArcsTangentOnEitherSide)
{
    for (bool inside:{false,true}) {
        Scene s;
        for (auto path:{GKTest::Fixtures::circle(0,0,50),
                        GKTest::Fixtures::circle(inside?25:100,0,inside?25:50)}) {
            auto p=path.start;
            for (auto c:path.commands) { s.add(p,c); p=c.end; }
        }
        auto r=s.check();
        ASSERT_TRUE(r) << r.detail;
        auto &d=r.value->disks;
        EXPECT_EQ(d.nodes.size(),7u);
        EXPECT_EQ(d.proofs.size(),2u);
        for (auto &q:d.proofs) EXPECT_TRUE(q.identity);
        EXPECT_GT(d.nodes[0].radius,eps/64);
    }
}

TEST(GKDisks, PackedCircleSecondIntersection)
{
    // Stored bits of two outward branches at a diagonal contact. A
    // near-zero tangent cross is not equality. Use independent circle
    // centres to recover the other intersection of the supporting circles.
    Point o(24.999999999999844,43.30127018922201);
    Point a(49.99999997755911,0.0014980281115658171),b(50,36.60254037844386);
    double r=50,s=49.999999999999957;
    auto centre=[&](Point p,double radius,int side) {
        MP u=(MP(p[0])-o[0])/2,v=(MP(p[1])-o[1])/2;
        MP h=side*sqrt(MP(radius)*radius/(u*u+v*v)-1);
        return std::array<MP,2>{u-h*v,v+h*u};
    };
    auto [x,y]=centre(a,r,-1);
    auto [u,v]=centre(b,s,1);
    MP scale=2*(x*v-y*u)/((x-u)*(x-u)+(y-v)*(y-v));
    MP dx=scale*(v-y),dy=scale*(x-u);
    auto distance=sqrt(dx*dx+dy*dy);
    EXPECT_GT(distance,MP("3.4569e-13"));
    EXPECT_LT(distance,MP("3.4570e-13"));
    // The other point lies ahead on both short arcs.
    EXPECT_GT(x*dy-y*dx,0);
    EXPECT_LT(u*dy-v*dx,0);
    EXPECT_GT(dx*(a[0]-o[0])+dy*(a[1]-o[1]),0);
    EXPECT_GT(dx*(b[0]-o[0])+dy*(b[1]-o[1]),0);
    Scene scene;
    scene.add(a,{o,ArcTo{r,r,0,false,true}});
    scene.add(o,{b,ArcTo{s,s,0,false,true}});
    EXPECT_FALSE(scene.check());
}

TEST(GKDisks, BothEndsOfLoopAndSplitJoin)
{
    Scene loop;
    loop.add({0,0},{{0,0},Cubic{{{4,0},{0,4}}}});
    auto r=loop.check();
    ASSERT_TRUE(r) << r.detail;
    auto &d=r.value->disks;
    ASSERT_EQ(d.nodes.size(),1u);
    EXPECT_EQ(d.nodes[0].last-d.nodes[0].first,2u);
    EXPECT_LT(d.strands[0].outside,d.strands[1].outside);
    EXPECT_FALSE(r.value->proof.leaves.empty());
    Scene s;
    ArcTo arc{2,2,0,false,true};
    s.add({2,0},{{0,2},arc});
    s.add({0,2},{{-2,0},arc},true);
    auto v=s.check();
    ASSERT_TRUE(v) << v.detail;
    EXPECT_EQ(v.value->disks.nodes.size(),s.v.nodes.size()+1);
    EXPECT_EQ(v.value->disks.strands[1].vertex,v.value->disks.strands[2].vertex);
    s.e.parts[1].geometry.start[0]=-0.;
    EXPECT_FALSE(s.check());
}

TEST(GKDisks, ReturnsNeighboursAndInteriorCrossings)
{
    Scene r;
    r.add({0,0},{{eps/256,0},Point(1,1)});
    auto ret=r.check();
    EXPECT_FALSE(ret);
    EXPECT_NE(ret.detail.find("D1"),std::string::npos) << ret.detail;
    Scene s;
    s.vertex({0,0}); s.vertex({eps/40,0});
    auto near=s.check();
    EXPECT_FALSE(near);
    EXPECT_NE(near.detail.find("D5"),std::string::npos) << near.detail;
    for (double x:{eps/256,eps/64,eps/16,.5,1.-eps/256}) {
        Scene crossing;
        crossing.add({0,0},{{1,0}});
        crossing.add({x,-1},{{x,1}});
        auto bad=crossing.check();
        EXPECT_FALSE(bad) << x;
        EXPECT_NE(bad.detail.find("page"),std::string::npos) << bad.detail;
    }
    Scene self;
    // x=3t(1-t), y=3t-9t^2+7t^3. Symmetric parameters
    // t and 1-t with t(1-t)=1/7 meet away from the diagonal.
    self.add({0,0},{{0,1},Cubic{{{1,1},{1,-1}}}});
    EXPECT_FALSE(self.check());
}

TEST(GKDisks, SeededIndependentGraphOrders)
{
    std::mt19937_64 g(0x4dee1a67);
    uint64_t hash=0;
    for (int k=0;k<128;++k) {
        Scene s;
        int n=3+int(g()%5);
        std::vector<std::pair<MP,size_t>> reference;
        for (int i=0;i<n;++i) {
            // x=4t and y=(a+bt)t. For distinct a the MP difference
            // at t=0,1 bounds the linear factor on the entire interval.
            // Equal a reduces the exact sign test to the quadratic term.
            double a=k%2?0.:4*i-n*2,b=double(64*i+1+g()%63)/1024;
            s.add({0,0},{{4,a+b},Point(2,a/2)});
        }
        // A west ray fixes the cyclic origin. Vary the input slopes
        // by reflecting in y and changing the curvature signs together.
        if (g()%2) {
            for (auto &v:s.v.nodes) if (v.position[0]) v.position[1]*=-1;
            for (auto &e:s.e.parts) {
                e.geometry.command.end[1]*=-1;
                auto &q=std::get<Point>(e.geometry.command.controls);
                q[1]*=-1;
            }
        }
        for (int i=0;i<n;++i) {
            auto &q=s.e.parts[i].geometry.command;
            MP start=2*MP(std::get<Point>(q.controls)[1]),end=q.end[1];
            for (int j=0;j<i;++j) {
                auto &z=s.e.parts[j].geometry.command;
                MP a=start-2*MP(std::get<Point>(z.controls)[1]),b=end-z.end[1];
                ASSERT_NE(b,0);
                ASSERT_GE(a*b,0);
            }
            reference.emplace_back((1023*start+end)/1024,2*i);
        }
        s.add({0,0},{{-1,0}});
        std::sort(reference.begin(),reference.end());
        auto r=s.check();
        ASSERT_TRUE(r) << r.detail;
        auto &d=r.value->disks;
        auto o=d.rotation.begin()+d.nodes[0].first;
        auto index=std::find(o,o+n+1,2*n)-o;
        for (int i=0;i<n;++i) {
            auto id=o[(index+i+1)%(n+1)];
            EXPECT_EQ(id,reference[i].second);
            hash=(hash^id)*1099511628211ULL;
        }
        // Force a transverse crossing in the interior of a line from
        // its two MP signed ordinates, at a random exact dyadic abscissa.
        double t=(1+g()%65534)*0x1p-16;
        Scene bad;
        bad.add({0,0},{{4,0}});
        bad.add({0,-t},{{4,1-t}});
        EXPECT_EQ((1-MP(t))*(-t)+MP(t)*(1-t),0);
        EXPECT_FALSE(bad.check());
    }
    std::cout<<"strict order digest "<<std::hex<<hash<<std::dec<<std::endl;
}

TEST(GKDisks, AbortPublishesNothing)
{
    Scene s;
    s.add({0,0},{{4,0}});
    Limits l;
    l.candidates=0;
    EXPECT_EQ(s.check(l).status,Status::LimitExceeded);
    s.token.cancel();
    EXPECT_EQ(s.check().status,Status::Cancelled);
}
}
