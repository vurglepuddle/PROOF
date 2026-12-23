// SPDX-License-Identifier: GPL-2.0-or-later
#include "geometry-reference.h"
#include "fixtures.h"
#include "reference.h"
#include "geom-kernel/area.h"
#include <algorithm>
#include <iostream>

using namespace Proof::GK;
using namespace GKTest;
namespace F = GKTest::Fixtures;
using Ref::Q;

namespace {
Ref::P exact(Point p) { return {p[0],p[1]}; }
Q exact_area(Subpath const &s)
{
    Q sum=0;
    Point a=s.start;
    for (auto const &cmd:s.commands) {
        Ref::Controls p{exact(a)};
        if (auto q=std::get_if<Point>(&cmd.controls)) p.push_back(exact(*q));
        else if (auto c=std::get_if<std::array<Point,2>>(&cmd.controls)) {
            for (auto v:*c) p.push_back(exact(v));
        } else if (cmd.controls.index()) throw std::invalid_argument("reference needs polynomial");
        p.push_back(exact(cmd.end));
        sum+=Ref::integral(p);
        a=cmd.end;
    }
    return sum+Ref::integral({exact(a),exact(s.start)});
}
}

TEST(GKReference, AreaInCommonFrame)
{
    CancelToken c;
    Work w({},c);
    for (auto const &path:{F::rectangle(0,0,100,100),F::rectangle(100,25,100,50),
                            F::polygon({{0,0},{100,100},{0,100},{100,0}}),F::parabola(-7,7),
                            F::slit(.4,50),F::v_stroke(.2,200,true)}) {
        for (double k:{1.,.001,-1.}) {
            auto a=signed_area(path,Geom::Affine(k,0,0,std::abs(k),100000,100000),1e-6,w);
            ASSERT_TRUE(a) << a.detail;
            Q ref=exact_area(path)*Q(k)*Q(std::abs(k));
            contains(*a.value,ref.convert_to<MP>());
            if (k!=.001 && ref!=0) EXPECT_LT(a.value->width(),1e-9*std::abs(ref.convert_to<double>()));
        }
    }
    auto tiny=F::rectangle(100000,100000,.001,.001);
    auto a=signed_area(tiny,{},1e-6,w);
    ASSERT_TRUE(a);
    contains(*a.value,exact_area(tiny).convert_to<MP>());
    EXPECT_LT(a.value->width(),1e-15);
    c.cancel();
    EXPECT_EQ(signed_area(tiny,{},1e-6,w).status,Status::Cancelled);
}

TEST(GKReference, ArcsAndSignedAreas)
{
    CancelToken c;
    Work w({},c);
    MP pi=acos(MP(-1));
    for (double r:{5.,25.,50.}) for (bool reverse:{true,false}) {
        auto p=F::circle(0,0,r,reverse);
        for (double x:{0.,100000.}) {
            auto a=signed_area(p,Geom::Affine(-2,0,.5,3,x,x),1e-6,w);
            ASSERT_TRUE(a) << a.detail;
            contains(*a.value,pi*r*r*(reverse?6:-6));
            EXPECT_LT(a.value->width(),1e-9*std::abs(a.value->hi));
        }
    }
    auto p=F::rectangle(0,0,2,3);
    p.commands[0].controls=ArcTo{0,3,0,false,true};
    p.commands.push_back({p.commands.back().end,ArcTo{2,3,0,true,false}});
    auto a=signed_area(p,{},1e-6,w);
    ASSERT_TRUE(a);
    contains(*a.value,MP(6));
}

TEST(GKReference, PolynomialFeetAndFold)
{
    auto f=Ref::normals({{0,0},{0,0},{1,0}},{0,1},2);
    EXPECT_TRUE(f.resolved); EXPECT_EQ(f.ends,1); EXPECT_EQ(f.inside,0);
    f=Ref::normals({{0,0},{1,0}},{Q(1)/2,1},1);
    EXPECT_EQ(f.side,1); EXPECT_EQ(f.inside,0);
    Ref::Controls p{{Q(9)/10,Q(81)/100},{1,Q(99)/100},{Q(11)/10,Q(121)/100}};
    for (int i=0;i<2;++i) {
        for (int j:{-1,0,1}) {
            Q d=Q(j)/(Q(1ull<<50)*Q(1ull<<50));
            auto x=Ref::normals(p,{-4+d,Q(7)/2+2*d},6);
            ASSERT_TRUE(x.resolved);
            EXPECT_EQ(x.inside,j+1);
            EXPECT_EQ(x.ends+x.side,0);
        }
        std::reverse(p.begin(),p.end());
    }
    EXPECT_FALSE(Ref::normals({{3,-1},{-1,1},{-1,-1},{3,1}},{1,1},1).resolved);
    EXPECT_FALSE(Ref::normals({{0,0},{0,0}},{1,1},1).resolved);
    // A cubic quarter is not an arc. Its mid-normal is an exact symmetry axis.
    Q h=Q(14)/25;
    EXPECT_EQ(Ref::normals({{1,0},{1,h},{h,1},{0,1}},{1,1},1).inside,1);
    EXPECT_EQ(Ref::normals({{0,0},{0,0},{1,0},{1,1}},{Q(1)/2,Q(1)/8},Q(1)/100).inside,1);
}

TEST(GKReference, ConicFeetAndFinalLabels)
{
    using Ref::Region;
    for (int x:{1,5,6,15,16}) {
        auto f=Ref::circle({0,0},5,{x,0},10);
        ASSERT_TRUE(f.resolved);
        EXPECT_EQ(f.inside,(x<15)+(x<5));
        EXPECT_EQ(f.side,(x==15)+(x==5));
        if (!f.side) {
            EXPECT_EQ(Ref::painted(Region::Inside,x<5,f.inside),x<5);
            EXPECT_EQ(Ref::painted(Region::Outside,x<5,f.inside),x>5 && x<15);
        }
    }
    EXPECT_FALSE(Ref::circle({0,0},5,{0,0},10).resolved);
    EXPECT_FALSE(Ref::quarter({0,0},{5,0},{0,5},{0,0},10).resolved);
    EXPECT_EQ(Ref::quarter({0,0},{5,0},{0,5},{3,4},1).inside,1);
    EXPECT_EQ(Ref::quarter({0,0},{5,0},{0,3},{3,Q(12)/5},1).inside,1);
    EXPECT_EQ(Ref::quarter({0,0},{5,0},{0,3},{5,0},1).ends,1);
    EXPECT_TRUE(Ref::painted(Region::Inset,true,0));
    EXPECT_FALSE(Ref::painted(Region::Inset,true,2));
    EXPECT_TRUE(Ref::painted(Region::Outset,false,1));
}

TEST(GKReference, Patches)
{
    using Ref::Location;
    EXPECT_EQ(Ref::round_cap({0,0},{-1,0},{-1,0},2),Location::In);
    EXPECT_EQ(Ref::round_cap({0,0},{-1,0},{1,0},2),Location::Out);
    EXPECT_EQ(Ref::round_join({0,0},{1,0},{0,1},{3,4},5),Location::Boundary);
    EXPECT_EQ(Ref::polygon({{0,0},{2,0},{0,2}},{1,1}),Location::Boundary);
    EXPECT_EQ(Ref::polygon({{0,0},{0,2},{2,2},{2,0}},{1,1}),Location::In);
    EXPECT_EQ(Ref::polygon({{0,0},{0,2},{2,2},{2,0}},{1,-1}),Location::Out);
}

TEST(GKReference, SeededIntegrals)
{
    CancelToken token;
    Work w({},token);
    uint64_t digest=0;
    for (int seed:{19,37}) {
        std::mt19937_64 g(seed);
        for (int i=0;i<128;++i) {
            auto path=F::random_cubic(g);
            auto a=signed_area(path,{},1e-6,w);
            ASSERT_TRUE(a);
            contains(*a.value,exact_area(path).convert_to<MP>());
            GKTest::hash(digest,*a.value);
        }
    }
    std::cout<<"area digest "<<std::hex<<digest<<std::dec<<'\n';
}
