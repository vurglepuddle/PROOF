// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/arrangement.h"
#include "geom-kernel/emit.h"
#include "fixtures.h"
#include "reference.h"
#include <iostream>
#include <numbers>
#include <chrono>
#include "leaf-digest.h"
#include "command-test.h"


namespace {
using namespace Proof::GK;
namespace F=GKTest::Fixtures;
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point t) { return std::chrono::duration<double>(Clock::now()-t).count(); }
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

struct Outcome { char const *stage; Status status; std::string reason; size_t edges=0; double through_emit=0; uint64_t bytes=0; size_t faces=0; uint64_t digest=0; };
Outcome assess(InputSet const &in,double eps=0x1p-24,double check_gap=0)
{
    CancelToken token;
    Work w({.full_samples=true},token);
    auto now=Clock::now();
    auto start=now;
    bool profile=std::getenv("GK_PROFILE");
    auto stamp=[&](char const *stage){
        if (profile) std::cout<<stage<<"="<<elapsed(now)<<" ";
        now=Clock::now();
    };
    auto p=make_pieces(in,eps,w);
    if (!p) return {"pieces",p.status,p.detail};
    stamp("make");
    auto c=pair_cover(*p.value,w);
    if (!c) return {"cover",c.status,c.detail};
    stamp("cover");
    if (profile) {
        GKTest::LeafDigest h;
        h.add(*c.value,*p.value);
        std::cout<<"pairs="<<w.counts().pairs<<" depth="<<w.counts().peak_depth
                 <<" exits="<<h.apart<<"/"<<h.joint<<"/"<<h.cross<<"/"<<h.all<<"/"<<h.band
                 <<" leaves="<<std::hex<<h.bits<<std::dec<<" ";
        now=Clock::now();
    }
    auto r=contacts(*p.value,*c.value,w);
    if (!r) return {"contacts",r.status,r.detail};
    stamp("contacts");
    if (profile) std::cout<<"runs="<<r.value->stretches.size()<<" ";
    auto seam=source_seams(in,*p.value,*r.value,w);
    if (!seam) return {"seams",seam.status,seam.detail};
    auto v=vertices(*p.value,*c.value,*r.value,w);
    stamp("vertices");
    if (profile) std::cout<<"vpairs="<<w.counts().pairs<<" cuts="<<w.counts().cuts<<" it="<<w.counts().intervals<<" closure="<<w.counts().closure<<" ";
    if (!v) return {"vertices",v.status,v.detail};
    auto b=bundles(in,*p.value,*r.value,*v.value,w);
    if (!b) return {"bundles",b.status,b.detail};
    stamp("bundles");
    if (std::getenv("GK_INFO")) {
        size_t touches=0,roots=0,distinct=0;
        for(auto id:v.value->events.conditional) {
            auto &z=r.value->stretches[id];
            touches+=z.contact==Contact::Touch;
            roots+=z.contact==Contact::TwoRoots;
            distinct+=z.contact==Contact::Distinct;
        }
        std::cout<<" T="<<touches<<" R="<<roots<<" D="<<distinct<<" S="<<v.value->events.runs.size()<<" ";
    }
    auto e=emit(in,*p.value,*v.value,*b.value,w,&*r.value);
    stamp("emit");
    if (!e) return {"emit",e.status,e.detail};
    EXPECT_LE(e.value->perturbation,5*p.value->eps);
    if (std::getenv("GK_INFO")) std::cout<<"bias="<<e.value->biased<<" ";
    if (check_gap<0) {
        EXPECT_EQ(e.value->biased,0);
        // The two small welded runs straddle the centre line. Verify both
        // intersection neighbourhoods, not an incidental subdivision count.
        double d=100+check_gap*eps;
        double h=std::sqrt((50-d/2)*(50+d/2));
        bool plus=false,minus=false;
        for (auto const &link:v.value->events.links) {
            auto a=v.value->events.cuts[link.a].at.segment,b=v.value->events.cuts[link.b].at.segment;
            if (p.value->segments[a].source.path==p.value->segments[b].source.path) continue;
            auto q=v.value->nodes[v.value->vertex[link.a]].position;
            double x=.6*q[0]+.8*q[1],y=.6*q[1]-.8*q[0];
            if (std::abs(x-d/2)<5*eps && std::abs(std::abs(y)-h)<h*.6)
                (y>0?plus:minus)=true;
        }
        EXPECT_TRUE(plus && minus);
    }
    auto through_emit=elapsed(start);
    auto map=strict_map(*e.value,*v.value,*b.value,p.value->eps,w);
    stamp("map");
    if (!map) return {"map",map.status,map.detail,e.value->parts.size(),through_emit,w.counts().bytes};
    Diagnostics d;
    auto before=w.counts();
    auto faces=certify(in,*p.value,*c.value,*r.value,*v.value,*b.value,*e.value,*map.value,d,w);
    if (d.retries && std::getenv("GK_INFO"))
        std::cout<<"rollback pairs="<<w.counts().pairs-before.pairs<<" bytes="<<w.counts().bytes-before.bytes<<" ";
    stamp("2c");
    if (std::getenv("GK_INFO"))
        std::cout<<"f="<<(faces?faces.value->cells.size():0)<<" checked="<<d.compared<<"/"<<d.skipped<<"/"<<d.unresolved<<" ";
    if (!faces) return {"2c",faces.status,d.stage+" "+faces.detail,e.value->parts.size(),through_emit,w.counts().bytes};
    uint64_t hash=0;
    for (auto &part:e.value->parts) {
        auto &g=part.geometry;
        for (Point point:{g.start,g.command.end})
            for (int axis:{0,1}) GKTest::hash(hash,Interval(point[axis]));
        GKTest::hash(hash,Interval(part.cost.upper));
        if (part.arc) {
            auto &arc=std::get<ArcTo>(g.command.controls);
            for (double x:{arc.rx,arc.ry,arc.degrees}) GKTest::hash(hash,Interval(x));
        }
    }
    for (auto &h:faces.value->sides)
        for (size_t i:{h.origin,h.next,h.face}) hash=(hash^i)*1099511628211ULL;
    for (auto z:faces.value->winding) hash=(hash^uint64_t(z))*1099511628211ULL;
    return {"2c",Status::Ok,"ok",e.value->parts.size(),through_emit,w.counts().bytes,
            faces.value->cells.size(),hash};
}

Set packing(int columns,int rows,bool cubic,bool ring=false)
{
    Set v;
    for (int i=0;i<columns*rows;++i) {
        double x=(i%columns)*100+(i/columns%2)*50,h=50*std::sqrt(3.);
        int row=i/columns;
        if (ring && row!=1 && i%columns==0) continue;
        if (!cubic) {
            v.push_back(circle(x,row*h,false));
            continue;
        }
        // Four quarter cubics bulge through their neighbours at
        // 60 degrees. Use six spans and share contact anchor bits.
        double y=row*h,u=(row+.5)*h,l=(row-.5)*h;
        Point a[]={{x+50,y},{x+25,u},{x-25,u},{x-50,y},{x-25,l},{x+25,l}};
        Point d[]={{0,50},{-h/2,25},{-h/2,-25},{0,-50},{h/2,-25},{h/2,25}};
        double k=4*(2-std::sqrt(3.))/3;
        Subpath path{a[0],{},true,{}};
        for (int j=0;j<6;++j) {
            int n=(j+1)%6;
            path.commands.push_back({a[n],std::array{a[j]+d[j]*k,a[n]-d[n]*k}});
        }
        v.push_back(std::move(path));
    }
    return v;
}

TEST(GKAvailability, CommonCentre)
{
    // 96 disjoint triangles, all tips meeting. The determinant beyond
    // the centre has the sign of the difference of the two slopes.
    Set paths;
    for (int i=0;i<96;++i) {
        double y=2*i-96;
        paths.push_back(F::polygon({{0,0},{100,y},{100,y+1}}));
    }
    InputSet in{{{paths,{},FillRule::NonZero,false,0}}};
    CancelToken token;
    Work w({},token);
    auto p=make_pieces(in,0x1p-24,w);
    ASSERT_TRUE(p);
    auto c=pair_cover(*p.value,w,true);
    ASSERT_TRUE(c);
    EXPECT_EQ(c.value->radial_pairs,192*191/2);
    for (bool flipped:{false,true}) {
        if (flipped) std::reverse(in.operands[0].paths.begin(),in.operands[0].paths.end());
        auto z=assess(in);
        ASSERT_STREQ(z.stage,"2c")<<z.reason;
        EXPECT_EQ(z.faces,97u);
        EXPECT_EQ(z.edges,288u);
    }
}

TEST(GKCost, Packed)
{
    if (!std::getenv("GK_PACKED")) GTEST_SKIP() << "Separate packing measurement";
    if (std::getenv("GK_STRETCH")) {
        for (int n:{4,8,12,20}) {
            InputSet in;
            for (auto &p:packing(n,n*3/4,false))
                in.operands.push_back({{std::move(p)},Geom::Affine(1.75,.125,.25,.625,900,-350),FillRule::NonZero,false,0});
            GKTest::timing("stretch-"+std::to_string(in.operands.size()),in);
        }
        return;
    }
    for (bool cubic:{false,true}) {
        auto v=packing(20,15,cubic);
        if (std::getenv("GK_COMMAND_TIME")) {
            GKTest::timing(cubic?"cubics":"arcs",{{{std::move(v),{},FillRule::NonZero,false,0}}});
            continue;
        }
        auto start=Clock::now();
        auto z=assess({{{std::move(v),{},FillRule::NonZero,false,0}}});
        std::cout<<"packed "<<(cubic?"cubic":"arc")<<" "<<z.stage<<" "<<z.edges<<" "<<z.reason
                 <<" through_emit="<<z.through_emit<<" seconds="<<elapsed(start)<<" bytes="<<z.bytes<<std::endl;
        // 831 contacts join 300 closed cycles in one component.
        EXPECT_EQ(z.faces,833);
        std::cout<<"packing digest "<<std::hex<<z.digest<<std::dec<<std::endl;
        EXPECT_STREQ(z.stage,"2c");
        EXPECT_EQ(z.status,Status::Ok) << z.reason;
        EXPECT_NE(z.status,Status::InvalidInput);
    }
}

TEST(GKAvailability, ShallowCrossingAndGaps)
{
    constexpr double eps=0x1p-24;
    for (double gap:{-10.,-1.,.1,1.,10.}) {
        double d=100+eps*gap;
        InputSet in{{{{circle(0,0,false),circle(.6*d,.8*d,false)}, {},FillRule::NonZero,false,0}}};
        auto z=assess(in,eps,gap);
        std::cout<<"gap "<<gap<<" "<<z.stage<<" "<<z.edges<<" "<<z.reason<<std::endl;
        EXPECT_EQ(z.status,Status::Ok) << z.reason;
        if (gap>0) EXPECT_EQ(z.edges,gap<1?10:8);
        EXPECT_EQ(z.faces,gap<0?4:3);
    }
}

TEST(GKAvailability, Census)
{
    int total=0,ok=0;
    uint64_t commands=0;
    uint64_t hash=0;
    auto run=[&](char const *name,Set paths,bool extra=false) {
        for (int mode=0;mode<3;++mode) {
            if (mode==1 && extra) continue;
            auto copy=paths;
            if (mode==1) round_points(copy);
            auto m=mode==2?Geom::Affine(1.75,.125,.25,.625,900,-350):Geom::Affine{};
            InputSet in{{{std::move(copy),m,FillRule::NonZero,false,0}}};
            auto start=Clock::now();
            auto z=assess(in);
            auto seconds=elapsed(start);
            if (mode==2 && std::string_view(name)=="petals" && z.status!=Status::Ok) {
                EXPECT_NE(z.reason.find("with operand 0, path 0, command 1"),std::string::npos);
                EXPECT_NE(z.reason.find("at operand 0, path 10, command 1"),std::string::npos);
                EXPECT_NE(z.reason.find("page ("),std::string::npos);
            }
            InputSet operands;
            for (auto &s:in.operands[0].paths) operands.operands.push_back({{s},m,FillRule::NonZero,false,0});
            auto tag=std::string(name)+"-"+std::array{"base","round","stretch"}[mode];
            commands=(commands^GKTest::commands(tag,operands,z.status==Status::Ok))*1099511628211ULL;
            ++total;
            ok+=z.status==Status::Ok;
            EXPECT_NE(z.status,Status::InvalidInput) << name << ' ' << z.reason;
            EXPECT_NE(z.status,Status::Cancelled);
            std::cout<<"census "<<name<<' '<<std::array{"base","round","stretch"}[mode]<<' '
                     <<z.stage<<' '<<z.edges<<' '<<z.reason<<" seconds="<<seconds<<" through_emit="<<z.through_emit<<std::endl;
            if (std::string_view(name)!="petals" || mode!=2) EXPECT_EQ(z.status,Status::Ok) << z.reason;
            if (mode==2 && std::string_view(name)=="petals" && std::getenv("GK_EPS_TRIAL")) {
                for (int factor:{2,4,8}) {
                    auto trial=assess(in,0x1p-24*factor);
                    std::cout<<"trial "<<factor<<" "<<trial.stage<<" "<<trial.edges<<" "<<trial.reason<<std::endl;
                }
            }
            if (std::string_view(name)=="inner" || std::string_view(name)=="touch")
                EXPECT_EQ(z.faces,3);
            if (std::string_view(name).starts_with("ring-")) EXPECT_EQ(z.faces,14);
            hash=(hash^z.digest)*1099511628211ULL;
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
    auto bez=circle(0,0,true);
    run("touch-cubic",{bez,circle(100,0,true)});
    run("copies-cubic",{bez,bez,bez});
    run("inner",{disk,F::circle(25,0,25)});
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
    for (bool cubic:{false,true}) {
        Set square,row;
        for (int i=0;i<9;++i) {
            row.push_back(circle(i*100,0,cubic));
            square.push_back(circle(i%3*100,i/3*100,cubic));
        }
        run(cubic?"row-cubic":"row-arc",row,true);
        run(cubic?"square-cubic":"square-arc",square,true);
        run(cubic?"packed-cubic":"packed-arc",packing(4,3,cubic),true);
        run(cubic?"ring-cubic":"ring-arc",packing(3,3,cubic,true),true);
        run(cubic?"join-cubic":"join-arc",{round_rect(0,0),circle(150,48,cubic)},true);
        run(cubic?"side-cubic":"side-arc",{round_rect(0,0),circle(150,30,cubic)},true);
    }
    std::cout<<"census commands digest "<<std::hex<<commands<<std::dec<<std::endl;
    EXPECT_EQ(total,72);
    std::cout<<"census total "<<ok<<"/"<<total<<" digest "<<std::hex<<hash<<std::dec<<std::endl;
}
}
