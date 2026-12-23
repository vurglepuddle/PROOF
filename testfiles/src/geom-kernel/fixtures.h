// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_FIXTURES_H
#define PROOF_GK_FIXTURES_H
#include "geom-kernel/types.h"
#include <random>
#include <cmath>

// Synthetic source commands only. No production geometry calls.
namespace GKTest::Fixtures {
using namespace Proof::GK;
inline Subpath polygon(std::initializer_list<Point> p,bool closed=true)
{
    Subpath s{*p.begin(),{},closed,{}};
    for (auto i=p.begin()+1;i!=p.end();++i) s.commands.push_back({*i});
    return s;
}
inline Subpath rectangle(double x,double y,double w,double h)
{
    return polygon({{x,y},{x+w,y},{x+w,y+h},{x,y+h}});
}
inline Subpath circle(double x,double y,double r,bool reverse=false,double phase=0)
{
    double a=r*std::cos(phase), b=r*std::sin(phase);
    Subpath s{{x+a,y+b},{},true,{}};
    for (int i=0;i<4;++i) {
        double c=a;
        a=reverse?b:-b;
        b=reverse?-c:c;
        s.commands.push_back({{x+a,y+b},ArcTo{r,r,0,false,!reverse}});
    }
    return s;
}
inline Subpath parabola(double a,double b)
{
    return {{a,a*a},{{{b,b*b},Point((a+b)*.5,a*b)}},false,{}};
}
inline Subpath cubic(Point a,Point b,Point c,Point d)
{
    return {a,{{d,std::array<Point,2>{b,c}}},false,{}};
}
inline Subpath v_stroke(double angle,double length,bool curved)
{
    auto p=polygon({{length,0},{0,0},{length*std::cos(angle),length*std::sin(angle)}},false);
    if (curved) {
        auto a=p.start;
        for (auto &cmd:p.commands) {
            auto d=cmd.end-a;
            auto n=Point(-d[1],d[0])*(.4/(3*length));
            cmd.controls=std::array<Point,2>{a+d/3+n,cmd.end-d/3+n};
            a=cmd.end;
        }
    }
    return p;
}
inline Subpath slit(double width,double depth) // micrometres
{
    double a=1000-width/2,b=1000+width/2;
    return polygon({{0,0},{a,0},{a,depth},{b,depth},{b,0},{2000,0},{2000,2000},{0,2000}});
}
inline std::vector<Subpath> cover(double eps)
{
    std::vector<Subpath> p;
    for (double k:{0.,.125,.5,.75,1.,2.,16.}) {
        double y=k*eps;
        p.push_back(polygon({{0,y},{1,y}},false));
        p.push_back(polygon({{1,y},{0,y}},false));
        p.push_back({{0,y},{{{1,y},Point(0,y)}},false,{}});
    }
    double m=.5;
    for (int i=1;i<=9;++i) {
        m/=10;
        p.push_back(polygon({{0,-m},{1,m}},false));
    }
    p.push_back(polygon({{.5,0},{1.5,0}},false));
    p.push_back(cubic({0,0},{0,0},{1,0},{1,1}));
    p.push_back(cubic({3,-1},{-1,1},{-1,-1},{3,1}));
    p.push_back(cubic({0,0},{3,4},{-2,4},{1,0}));
    p.push_back(cubic({0,0},{1,0},{-1,0},{0,0}));
    p.push_back(polygon({{0,0},{0,0}},false));
    p.push_back(circle(0,0,1));
    p.push_back(circle(0,0,1,true));
    double h=4*(std::sqrt(2.)-1)/3;
    p.push_back(cubic({1,0},{1,h},{h,1},{0,1}));
    return p;
}
inline Subpath random_cubic(std::mt19937_64 &g)
{
    auto coord=[&]() { return (int(g()%2049)-1024)/16.; };
    auto point=[&]() { return Point{coord(),coord()}; };
    auto a=point(),b=point(),c=point(),d=point();
    return cubic(a,b,c,d);
}
}
#endif
