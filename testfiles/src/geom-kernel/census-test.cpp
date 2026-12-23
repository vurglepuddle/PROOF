// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/emit.h"
#include "fixtures.h"
#include "reference.h"
#include <iostream>
#include <numbers>

namespace {
using namespace Proof::GK;
namespace F=GKTest::Fixtures;
using Set=std::vector<Subpath>;
constexpr double pi=std::numbers::pi;
Point radial(double r,double a) { return Point(r*std::cos(a),r*std::sin(a)); }
Subpath circle(double x,double y,bool cubic)
{
    auto a=F::circle(x,y,50);
    if (cubic) {
        Point p=a.start;
        for (auto &c:a.commands) {
            auto tangent=[&](Point v){return Point(y-v[1],v[0]-x)*(4*(std::sqrt(2.)-1)/3);};
            c.controls=std::array{p+tangent(p),c.end-tangent(c.end)};
            p=c.end;
        }
    }
    return a;
}
Subpath round_rect(double x,double y) {
    ArcTo r{12,12,0,false,true};
    return {{x+12,y},{{{x+88,y}},{{x+100,y+12},r},{{x+100,y+48}},{{x+88,y+60},r},
                      {{x+12,y+60}},{{x,y+48},r},{{x,y+12}},{{x+12,y},r}},true,{}};
}
void round_points(Set &paths)
{
    auto point=[](Point &q){for (int i:{0,1}) q[i]=std::round(1000*q[i])/1000;};
    for (auto &s:paths) {
        point(s.start);
        for (auto &c:s.commands) {
            point(c.end);
            if (auto q=std::get_if<Point>(&c.controls)) point(*q);
            if (auto v=std::get_if<std::array<Point,2>>(&c.controls)) for (auto &q:*v) point(q);
        }
    }
}

struct Outcome { char const *stage; Status status; std::string reason; size_t edges=0; };
Outcome assess(InputSet const &in)
{
    CancelToken token;
    Work w({},token);
    auto p=make_pieces(in,0x1p-24,w);
    if (!p) return {"pieces",p.status,p.detail};
    auto c=pair_cover(*p.value,w);
    if (!c) return {"cover",c.status,c.detail};
    auto r=contacts(*p.value,*c.value,w);
    if (!r) return {"contacts",r.status,r.detail};
    auto v=vertices(*p.value,*c.value,*r.value,w);
    if (!v) return {"vertices",v.status,v.detail};
    auto b=bundles(in,*p.value,*r.value,*v.value,w);
    if (!b) return {"bundles",b.status,b.detail};
    auto e=emit(in,*p.value,*v.value,*b.value,w);
    if (!e) return {"emit",e.status,e.detail};
    EXPECT_LE(e.value->perturbation,5*p.value->eps);
    return {"emit",Status::Ok,"ok",e.value->parts.size()};
}

TEST(GKAvailability, Census)
{
    int total=0,ok=0;
    uint64_t hash=0;
    auto run=[&](char const *name,Set paths) {
        for (int mode=0;mode<3;++mode) {
            auto copy=paths;
            if (mode==1) round_points(copy);
            auto m=mode==2?Geom::Affine(1.75,.125,.25,.625,900,-350):Geom::Affine{};
            auto z=assess({{{std::move(copy),m,FillRule::NonZero,false,0}}});
            ++total;
            ok+=z.status==Status::Ok;
            EXPECT_NE(z.status,Status::InvalidInput) << name << ' ' << z.reason;
            EXPECT_NE(z.status,Status::Cancelled);
            std::cout<<"census "<<name<<' '<<std::array{"base","round","stretch"}[mode]<<' '
                     <<z.stage<<' '<<z.edges<<' '<<z.reason<<std::endl;
            GKTest::hash(hash,Interval(double(z.edges)));
            for (unsigned char c:z.reason) hash=(hash^c)*1099511628211ULL;
        }
    };
    for (bool cubic:{false,true}) {
        Set v;
        for (int i=0;i<24;++i) v.push_back(circle((i%6)*80,(i/6)*70,cubic));
        run(cubic?"cubic-grid":"arc-grid",v);
    }
    auto disk=F::circle(0,0,50);
    run("touch",{disk,F::circle(100,0,50)});
    run("copies",{disk,disk,disk});
    run("rings",{disk,F::circle(0,0,40,true),F::circle(0,0,30),F::circle(0,0,20,true)});
    Set rects;
    for (int i=0;i<12;++i) rects.push_back(F::rectangle((i%4)*80,(i/4)*60,80,60));
    run("rectangles",rects);
    for (int turn:{0,1}) {
        Set v;
        for (int i=0;i<9;++i) {
            auto origin=radial(30*std::sqrt(3.),pi/6*(1+turn))*(i%3)
                       +radial(30*std::sqrt(3.),pi/6*(3+turn))*(i/3);
            Subpath s{origin+radial(30,turn*pi/6),{},true,{}};
            for (int j=1;j<6;++j) s.commands.push_back({origin+radial(30,(turn+2*j)*pi/6)});
            v.push_back(s);
        }
        run(turn?"hex30":"hex",v);
    }
    Set petals;
    for (int i=0;i<12;++i) {
        auto x=radial(1,i*pi/6),y=Point(-x[1],x[0]);
        petals.push_back({{0,0},{{x*80,std::array{x*25-y*5,x*80-y*14}},
                                 {{0,0},std::array{x*80+y*14,x*25+y*5}}},true,{}});
    }
    run("petals",petals);
    run("round-rect",{round_rect(0,0),round_rect(100,15)});
    Subpath star{{50,0},{},true,{}};
    for (int i=1;i<10;++i) star.commands.push_back({radial(i%2?22:50,i*pi/5)});
    run("star",{star,disk});
    run("eight",{{{-50,-30},{{{50,30},std::array{Point(-20,-30),Point(20,30)}},
                   {{50,-30}},{{-50,30},std::array{Point(20,-30),Point(-20,30)}}},true,{}}});
    run("retrace",{F::polygon({{0,0},{80,0},{20,0},{80,0},{80,50},{0,50}})});
    EXPECT_EQ(total,39);
    std::cout<<"census total "<<ok<<"/"<<total<<" digest "<<std::hex<<hash<<std::dec<<std::endl;
}
}
