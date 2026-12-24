// SPDX-License-Identifier: GPL-2.0-or-later
#include "command-test.h"
#include "geom-kernel/extract-detail.h"
#include <bit>
#include <sstream>
#include "fixtures.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <random>

namespace GKTest {
namespace {
using namespace Proof::GK;
using namespace Fixtures;
using Op=PathfinderOp;
constexpr char const *names[]={"Unite","MinusFront","MinusBack","Intersect","Exclude",
                               "Divide","Trim","Merge","Crop","Outline"};
Operand filled(std::vector<Subpath> p,FillRule f=FillRule::NonZero) {return {std::move(p),{},f,false,0};}

Subpath path(Shape const &s,Contour const &c)
{
    Subpath p{};
    for (auto u:c.edges) {
        auto [a,b]=s.geometry->at(u.primitive);
        if (u.reversed) {
            std::swap(a,b.end);
            if (auto h=std::get_if<std::array<Point,2>>(&b.controls)) std::swap((*h)[0],(*h)[1]);
            if (auto r=std::get_if<ArcTo>(&b.controls)) r->sweep=!r->sweep;
        }
        if (p.commands.empty()) p.start=a;
        else EXPECT_EQ(p.commands.back().end,a);
        p.commands.push_back(b);
    }
    p.closed=c.kind!=ContourKind::Open;
    if (p.closed) EXPECT_EQ(p.start,p.commands.back().end);
    return p;
}
Operand feed(Shape const &s)
{
    Operand o;
    for (auto &c:s.contours) o.paths.push_back(path(s,c));
    return o;
}

// Independent line integral. Add the signed area between each chord
// and curve in a nearby frame. Ellipse sectors use normalized chords.
long double area(Shape const &s)
{
    long double total=0;
    for (auto &c:s.contours) {
        auto p=path(s,c);
        if (!p.closed) continue;
        auto cross=[](Point a,Point b){return (long double)a[0]*b[1]-(long double)a[1]*b[0];};
        long double sum=0;
        Point a=p.start;
        for (auto &g:p.commands) {
            auto d=g.end-a;
            sum+=cross(a-p.start,g.end-p.start)/2;
            if (auto h=std::get_if<Point>(&g.controls)) sum+=cross(*h-a,d)/3;
            if (auto h=std::get_if<std::array<Point,2>>(&g.controls)) {
                auto u=(*h)[0]-a,v=(*h)[1]-a;
                sum+=(3*cross(u,v)+3*cross(u,d)+6*cross(v,d))/20;
            }
            if (auto r=std::get_if<ArcTo>(&g.controls)) {
                long double t=r->degrees*std::numbers::pi_v<long double>/180;
                auto x=(d[0]*cosl(t)+d[1]*sinl(t))/r->rx,y=(d[1]*cosl(t)-d[0]*sinl(t))/r->ry;
                auto u=hypotl(x,y)/2;
                auto v=2*asinl(std::min(1.L,u));
                if (r->large_arc) v=2*std::numbers::pi_v<long double>-v;
                sum+=(r->sweep?1:-1)*std::abs(r->rx*r->ry)*std::max(1.L,u*u)*(v-sinl(v))/2;
            }
            a=g.end;
        }
        EXPECT_EQ(sum>0,c.kind==ContourKind::Outer);
        total+=sum;
    }
    return total;
}
uint64_t digest(PathfinderResult const &r)
{
    uint64_t hash=0;
    auto add=[&](uint64_t v){hash=(hash^v)*1099511628211ULL;};
    auto dbl=[&](double x){add(std::bit_cast<uint64_t>(x));};
    auto point=[&](Point p){dbl(p[0]);dbl(p[1]);};
    for (auto &s:r.shapes) {
        add(s.paint_owner.value_or(-1));
        for (auto i:s.covering) add(i);
        for (auto &c:s.contours) {
            add(unsigned(c.kind)); add(c.parent.value_or(-1));
            for (auto j:c.nodes) add(unsigned(j));
            for (auto &g:path(s,c).commands) {
                point(g.end); add(g.controls.index());
                if (auto h=std::get_if<Point>(&g.controls)) point(*h);
                if (auto h=std::get_if<std::array<Point,2>>(&g.controls)) for (auto v:*h) point(v);
                if (auto a=std::get_if<ArcTo>(&g.controls)) {
                    dbl(a->rx); dbl(a->ry); dbl(a->degrees); add(a->sweep); add(a->large_arc);
                }
            }
            for (auto v:c.spans) {dbl(v.from);dbl(v.to);}
            for (auto &v:c.sources) {
                add(v.operand);add(v.segment);add(v.reversed);dbl(v.t0);dbl(v.t1);dbl(v.progress0);dbl(v.progress1);
            }
        }
    }
    return hash;
}

void picture(std::string name,int op,PathfinderResult const *result)
{
    auto dir=std::getenv("GK_PICTURES");
    if (!dir) return;
    std::filesystem::create_directories(dir);
    static size_t row=0;
    if (op==0) ++row;
    auto file=[&](std::string tag){ return std::filesystem::path(dir)/(tag+".svg"); };
    std::ostringstream body;
    body<<std::setprecision(17);
    if (!result || result->shapes.empty()) {
        body<<"<text x='44' y='83' fill='#702136'>"<<(result?"empty":"refused")<<"</text>";
    } else {
        Point a{1e20,1e20},b=-a;
        for (auto &p:*result->shapes[0].geometry) for (int i:{0,1}) {
            a[i]=std::min({a[i],p.start[i],p.command.end[i]});
            b[i]=std::max({b[i],p.start[i],p.command.end[i]});
        }
        double scale=115/std::max({b[0]-a[0],b[1]-a[1],1.e-10});
        auto mid=(a+b)*.5;
        body<<"<g transform='translate(75 88) scale("<<scale<<" "<<-scale<<") translate("<<-mid[0]<<" "<<-mid[1]<<")'>";
        auto pt=[&](Point p) {body<<p[0]<<" "<<p[1]<<" ";};
        size_t i=0;
        for (auto &s:result->shapes) {
            auto fill=op==9?"none":std::array{"#b2d6e8","#edc488","#a5dbb3","#c2b7ea"}[i++%4];
            body<<"<path fill='"<<fill<<"' stroke='#183850' stroke-width='"<<.8/scale<<"' d='";
            for (auto &c:s.contours) {
                auto p=path(s,c);
                body<<"M";pt(p.start);
                for (auto &g:p.commands) {
                    body<<"LQCA"[g.controls.index()];
                    if (auto h=std::get_if<Point>(&g.controls)) pt(*h);
                    if (auto h=std::get_if<std::array<Point,2>>(&g.controls)) for (auto m:*h) pt(m);
                    if (auto r=std::get_if<ArcTo>(&g.controls))
                        body<<r->rx<<" "<<r->ry<<" "<<r->degrees<<" "<<r->large_arc<<" "<<r->sweep<<" ";
                    pt(g.end);
                }
                if (p.closed) body<<"Z";
            }
            body<<"'/>";
        }
        for (auto &g:*result->shapes[0].geometry) for (auto p:{g.start,g.command.end})
            body<<"<circle fill='#c01736' cx='"<<p[0]<<"' cy='"<<p[1]<<"' r='"<<1.45/scale<<"'/>";
        body<<"</g>";
    }
    std::string tag=name+" "+names[op];
    body<<"<text font-size='9' x='4' y='12'>"<<tag<<"</text>";
    std::string svg="<svg xmlns='http://www.w3.org/2000/svg' ";
    std::ofstream(file(name+"-"+names[op]))<<svg<<"viewBox='0 0 155 158'>"<<body.str()<<"</svg>";
    static std::string board;
    if (op==0 && (row-1)%7==0) board.clear();
    board+="<g transform='translate("+std::to_string(op*155)+" "+std::to_string((row-1)%7*158)+")'>"+body.str()+"</g>";
    if (op==9) std::ofstream(file("sheet-"+std::to_string((row-1)/7)))
        <<svg<<"width='1550' height='1106'><rect width='100%' height='100%' fill='white'/>"<<board<<"</svg>";
}

auto make(InputSet const &in,Limits l={})
{
    CancelToken token;
    return build_arrangement(std::make_shared<InputSet const>(in),{},l,token);
}
auto request(Map const &m,Op op=Op::Unite,bool fresh=false,bool simplify=true)
{
    CancelToken token;
    Limits l; l.fresh_validation=fresh;
    PathfinderOptions o;
    o.simplify=simplify;
    return pathfinder(m,op,o,{},l,token);
}
}

void timing(std::string const &name,InputSet in)
{
    Limits l;
    l.full_samples=std::getenv("GK_FULL")!=nullptr;
    CancelToken c;
    auto start=std::chrono::steady_clock::now();
    if (std::getenv("GK_SEPARATE")) {
        InputSet inputs;
        for (auto &path:in.operands.front().paths) inputs.operands.push_back(filled({path}));
        in=std::move(inputs);
    }
    auto map=build_arrangement(std::make_shared<InputSet const>(std::move(in)),{},l,c);
    auto built=std::chrono::steady_clock::now();
    ASSERT_TRUE(map.result)<<map.diagnostics.stage<<" "<<map.result.detail;
    auto r=pathfinder(*map.result.value,Op::Unite,{},{},l,c);
    auto end=std::chrono::steady_clock::now();
    ASSERT_TRUE(r.result)<<r.diagnostics.stage<<" "<<r.result.detail;
    auto &d=r.diagnostics;
    auto seconds=[](auto duration){return std::chrono::duration<double>(duration).count();};
    std::cout<<"command "<<name<<" map="<<seconds(built-start)<<" extract="<<seconds(end-built)
             <<" edges="<<r.result.value->shapes.front().geometry->size()<<" total="<<seconds(end-start)<<" bytes="<<map.diagnostics.work.bytes+d.work.bytes
             <<" skip_edges="<<d.unprobed_edges<<" compared="<<d.compared<<" splices="<<d.splices
             <<" cleanup="<<d.cleanup_intervals<<"/"<<d.first_check<<" rounds="<<d.cleanup_rounds<<" blocked="<<d.blocked
             <<" fresh="<<d.revalidated<<" predicate="<<d.predicate
             <<" digest "<<std::hex<<digest(*r.result.value)<<std::dec<<std::endl;
}

uint64_t commands(std::string const &name,InputSet const &in,bool expect)
{
    SCOPED_TRACE(name);
    CancelToken c;
    auto map=make(in);
    EXPECT_EQ(bool(map.result),expect)<<map.diagnostics.stage<<" "<<map.result.detail;
    uint64_t hash=0;
    double areas[10]{};
    PathfinderOptions o;
    for (size_t i=0;i<in.operands.size();++i) o.paint_class.push_back(i%2);
    for (int i=0;i<10;++i) {
        SCOPED_TRACE(names[i]);
        if (!map.result) { picture(name,i,nullptr); continue; }
        auto start=std::chrono::steady_clock::now();
        auto r=pathfinder(*map.result.value,Op(i),o,{},{},c);
        auto time=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        EXPECT_TRUE(r.result)<<r.diagnostics.stage<<" "<<r.result.detail;
        EXPECT_LE(r.diagnostics.cleanup_intervals,2*r.diagnostics.first_check);
        EXPECT_LE(r.diagnostics.cleanup_rounds,3u);
        if (r.result && i==0 && (name=="packed-arc-stretch" || name=="ring-arc-stretch")) {
            // Exercise genuine repeated D6 conflicts, including a trial
            // with only the original publication's exact allowance.
            EXPECT_GT(r.diagnostics.blocked,0u);
            EXPECT_GT(r.diagnostics.splices,0u);
            Diagnostics d=(**map.result.value).evidence;
            Work w({},c);
            auto replay=Detail::checked([&] {return Detail::extract(*map.result.value,Op(i),o,d,w,true);});
            EXPECT_TRUE(bool(replay))<<replay.detail;
            if (replay) EXPECT_EQ(digest(*replay.value),digest(*r.result.value));
            EXPECT_EQ(d.blocked,r.diagnostics.blocked);
            auto keep=o;
            keep.simplify=false;
            auto plain=pathfinder(*map.result.value,Op(i),keep,{},{},c);
            EXPECT_TRUE(bool(plain.result));
            auto &used=plain.diagnostics.work;
            for (Limits l:{Limits{.intervals=used.intervals},Limits{.bytes=used.bytes},
                           Limits{.output_bytes=used.output_bytes},Limits{.edges=used.edges},
                           Limits{.intervals=used.intervals+r.diagnostics.first_check}}) {
                auto tight=pathfinder(*map.result.value,Op(i),o,{},l,c);
                EXPECT_TRUE(bool(tight.result))<<tight.result.detail;
                if (tight.result && plain.result)
                    EXPECT_EQ(digest(*tight.result.value),digest(*plain.result.value));
                EXPECT_LE(tight.diagnostics.work.intervals,l.intervals);
                EXPECT_LE(tight.diagnostics.cleanup_intervals,2*tight.diagnostics.first_check);
            }
        }
        if (i==0 && std::getenv("GK_INFO") && r.result && !r.result.value->shapes.empty())
            std::cout<<"unite "<<name<<" edges="<<r.result.value->shapes.front().geometry->size()
                     <<" seconds="<<time<<" splices="<<r.diagnostics.splices<<" cleanup="<<r.diagnostics.cleanup_intervals<<"/"<<r.diagnostics.first_check<<" rounds="<<r.diagnostics.cleanup_rounds<<" blocked="<<r.diagnostics.blocked<<" "<<r.diagnostics.predicate<<std::endl;
        picture(name,i,r.result?&*r.result.value:nullptr);
        if (!r.result) continue;
        auto &v=*r.result.value;
        EXPECT_EQ(v.shapes.empty(),r.result.status==Status::OkEmpty);
        Work w({},c);
        for (auto &s:v.shapes) {
            EXPECT_TRUE(validate_shape(s,in,w));
            areas[i]+=area(s);
        }
        hash=(hash^digest(v))*1099511628211ULL;
    }
    double tol=std::max(1.e-10,areas[0]*1.e-8);
    EXPECT_NEAR(areas[0],areas[5],tol);
    EXPECT_NEAR(areas[0],areas[6],tol);
    EXPECT_NEAR(areas[0],areas[7],tol);
    if (name.ends_with("-duplicate")) {
        EXPECT_EQ(areas[0],areas[3]);
        EXPECT_EQ(areas[1],0);
        EXPECT_EQ(areas[2],0);
        EXPECT_EQ(areas[4],0);
    }
    if (name=="circles-0.000001") {
        EXPECT_NEAR(areas[1],1.e-4,1.e-7);
        EXPECT_NEAR(areas[2],1.e-4,1.e-7);
    }
    if (in.operands.size()==2) {
        EXPECT_NEAR(areas[4],areas[0]-areas[3],tol);
        EXPECT_NEAR(areas[1]+areas[2],areas[4],tol);
    }
    return hash;
}
namespace {
TEST(GKCommands, CircleNumbers)
{
    uint64_t hash=0;
    for (double x:{0.,37.,1.e-9,1.e-6,60.,100.,25.,-1.}) {
        auto a=circle(0,0,50),b=circle(x==37 || x==-1?0:x,0,x==25?25:50,x==-1,x==37?37*std::numbers::pi/180:0);
        InputSet in{{filled({a}),filled({b})}};
        hash^=commands("circles-"+(x==1.e-9?"nano":std::to_string(x)),in);
        CancelToken token;
        for (auto op:{BoolOp::Difference,BoolOp::Intersection,BoolOp::Exclusion,BoolOp::Union}) {
            auto r=boolean(in,op,{},{},token);
            ASSERT_TRUE(r.result)<<x<<" "<<r.result.detail;
            auto &s=*r.result.value;
            auto value=area(s);
            auto full=2500*std::numbers::pi;
            if (x==60) {
                double answer[]={13471.487177941,5617.5055439664,2236.4760900081,11235.011087933};
                EXPECT_NEAR(value,answer[unsigned(op)],1.e-6);
            }
            if (x==25 && op==BoolOp::Difference) EXPECT_NEAR(value,5890.486225481,1.e-6);
            if (x==100 && op==BoolOp::Intersection) EXPECT_EQ(r.result.status,Status::OkEmpty);
            if (x==100 && op==BoolOp::Union) EXPECT_EQ(s.contours.size(),2);
            if (x==0 || x==-1 || x==37) {
                if (op==BoolOp::Difference || op==BoolOp::Exclusion) EXPECT_EQ(r.result.status,Status::OkEmpty);
                else EXPECT_NEAR(value,full,1.e-6);
            }
            EXPECT_LE(r.diagnostics.perturbation,5*r.diagnostics.used_eps);
            if (x==1.e-9 && op==BoolOp::Difference) {
                auto limit=4*r.diagnostics.perturbation*200*std::numbers::pi;
                EXPECT_LT(std::abs(value-1.e-7),limit);
            }
            if (x==1.e-6 && op==BoolOp::Difference) {
                std::cout<<"crescent A="<<std::setprecision(13)<<value<<std::endl;
                EXPECT_NEAR(value,.0001,1.e-7);
                std::swap(in.operands[0],in.operands[1]);
                auto z=boolean(in,op,{},{},token);
                ASSERT_TRUE(z.result)<<z.result.detail;
                auto other=area(*z.result.value);
                std::cout<<"crescent B="<<other<<std::endl;
                EXPECT_NEAR(other,.0001,1.e-7);
                std::swap(in.operands[0],in.operands[1]);
            }
        }
    }
    std::cout<<"circle commands digest "<<std::hex<<hash<<std::dec<<std::endl;
}

TEST(GKCommands, TableAndOwners)
{
    CancelToken token;
    InputSet in{{filled({rectangle(0,0,100,100)}),filled({rectangle(50,50,100,100)})}};
    auto m=make(in);
    ASSERT_TRUE(m.result);
    double expected[]={17500,7500,7500,2500,15000,17500,17500,17500,2500,0};
    size_t count[]={1,1,1,1,1,3,2,1,1,12};
    for (int i=0;i<10;++i) {
        SCOPED_TRACE(names[i]);
        PathfinderOptions o;
        o.paint_class={1,1};
        auto r=pathfinder(*m.result.value,Op(i),o,{},{},token);
        ASSERT_TRUE(r.result)<<r.result.detail;
        auto &out=*r.result.value;
        EXPECT_EQ(out.shapes.size(),count[i]);
        EXPECT_EQ(out.grouped,i>=5);
        double total=0;
        for (auto &s:out.shapes) {
            total+=area(s);
            if (i<5 || i==7 || i==8) EXPECT_EQ(*s.paint_owner,i==1 || i==8?0:1);
            if (i==9) EXPECT_EQ(s.contours.front().kind,ContourKind::Open);
        }
        EXPECT_EQ(total,expected[i]);
    }
    auto d=request(*m.result.value,Op::Divide);
    ASSERT_TRUE(d.result);
    auto g=d.result.value->shapes.front().geometry;
    std::vector<int> seen(g->size());
    for (auto &s:d.result.value->shapes) {
        EXPECT_EQ(s.paint_owner,s.covering.back());
        EXPECT_EQ(s.geometry,g);
        for (auto &c:s.contours) for (auto e:c.edges) seen[e.primitive]+=e.reversed?-1:1;
    }
    EXPECT_EQ(std::count(seen.begin(),seen.end(),0),4);
    auto no=request(*m.result.value,Op::Merge);
    EXPECT_EQ(no.result.status,Status::InvalidInput);
    PathfinderOptions o;
    o.drop_unpainted=true;
    EXPECT_EQ(pathfinder(*m.result.value,Op::Trim,o,{},{},token).result.status,Status::InvalidInput);
    o.has_fill={true,false};
    auto visible=pathfinder(*m.result.value,Op::Trim,o,{},{},token);
    ASSERT_TRUE(visible.result); ASSERT_EQ(visible.result.value->shapes.size(),1);
    EXPECT_EQ(area(visible.result.value->shapes.front()),7500);
    auto stripe=filled({rectangle(2,2,15,2),rectangle(2,6,15,2)});
    auto v=make({{in.operands.front(),stripe}});
    ASSERT_TRUE(v.result);
    auto multi=request(*v.result.value,Op::Intersect);
    ASSERT_TRUE(multi.result);
    EXPECT_TRUE(multi.result.value->multi_component);
}

// The regions are cut wherever something else shows through.
TEST(GKCommands, WhatShows)
{
    CancelToken token;
    auto box=[](double x,double y,double w=100){return filled({rectangle(x,y,w,w)});};
    auto m=make({{box(0,0),box(50,50),box(75,25)}});
    ASSERT_TRUE(m.result);
    using Row=std::pair<std::vector<size_t>,double>;
    auto rows=[&](Op op,PathfinderOptions const &o) {
        std::vector<Row> v;
        auto r=pathfinder(*m.result.value,op,o,{},{},token);
        EXPECT_TRUE(r.result)<<r.result.detail;
        if (r.result) for (auto &s:r.result.value->shapes) {
            v.push_back({s.visible,area(s)});
            if (!s.visible.empty()) EXPECT_EQ(*s.paint_owner,s.visible.back());
        }
        std::sort(v.begin(),v.end());
        return v;
    };
    PathfinderOptions o;
    o.see_through={false,false,false};
    EXPECT_EQ(rows(Op::Trim,o),(std::vector<Row>{{{0},6875},{{1},4375},{{2},10000}}));
    o.see_through={false,true,false};
    EXPECT_EQ(rows(Op::Trim,o),(std::vector<Row>{{{0},6875},{{0,1},1250},{{1},3125},{{2},10000}}));
    // Without a fill in front, what is under it shows.
    o.has_fill={true,true,false};
    for (auto &[v,a]:rows(Op::Divide,o)) EXPECT_TRUE(v.empty() || v.back()!=2);
    o.see_through={false,false,false};
    auto d=rows(Op::Divide,o);
    EXPECT_EQ(d.size(),7);
    EXPECT_EQ(std::count_if(d.begin(),d.end(),[](auto &r){return r.first.empty();}),1);
    o.drop_unpainted=true;
    EXPECT_EQ(rows(Op::Divide,o).size(),6);
    o={}; o.see_through={false,true,false}; o.paint_class={7,7,9};
    // Equal paints join, but not with the place where one shows through the other.
    auto e=rows(Op::Merge,o);
    double total=0;
    for (auto &[v,a]:e) total+=a;
    EXPECT_EQ(total,21250);
    EXPECT_TRUE(std::any_of(e.begin(),e.end(),[](auto &r){return r.first==std::vector<size_t>{0,1};}));
    o={}; o.see_through={true,true,false};
    // The front shape only cuts, and what is under it counts from the next one down.
    EXPECT_EQ(rows(Op::Crop,o),(std::vector<Row>{{{0},625},{{0,1},1250},{{1},4375}}));
    EXPECT_FALSE(pathfinder(*m.result.value,Op::Unite,o,{},{},token).result);
    o.see_through.pop_back();
    EXPECT_FALSE(pathfinder(*m.result.value,Op::Trim,o,{},{},token).result);
}

TEST(GKCommands, Cases)
{
    uint64_t hash=0;
    auto box=[](double x,double y,double w=100){return filled({rectangle(x,y,w,w)});};
    auto a=box(0,0);
    auto add=[&](std::string name,std::vector<Operand> inputs) {
        hash=(hash^commands(name,{inputs}))*1099511628211ULL;
    };
    add("cross",{a,box(50,50)});
    add("nested",{a,box(25,25,50)});
    add("three",{a,box(25,25),box(50,0)});
    add("stacked",{a,a,a});
    add("vertex",{a,box(100,100)});
    add("side",{a,box(100,0)});
    add("figure-eight",{filled({polygon({{0,0},{100,100},{0,100},{100,0}})}),box(75,30,60)});
    auto ring=filled({rectangle(0,0,100,100),rectangle(10,10,80,80),rectangle(20,20,60,60),
                      rectangle(30,30,40,40)},FillRule::EvenOdd);
    add("islands",{ring,box(120,0)});
    auto m=make({{ring}});
    ASSERT_TRUE(m.result);
    auto r=request(*m.result.value);
    ASSERT_TRUE(r.result);
    auto &s=r.result.value->shapes.front();
    EXPECT_EQ(area(s),5600);
    ASSERT_EQ(s.contours.size(),4);
    size_t depth=0;
    for (auto &c:s.contours) {
        auto p=c.parent;
        while (p) {++depth; p=s.contours.at(*p).parent;}
    }
    EXPECT_EQ(depth,6);
    auto cutter=filled({polygon({{-10,50},{110,50}},false)});
    cutter.cutter=true;
    add("cut",{a,cutter});
    m=make({{a,cutter}});
    ASSERT_TRUE(m.result);
    auto cut=request(*m.result.value,Op::Divide);
    ASSERT_TRUE(cut.result);
    ASSERT_EQ(cut.result.value->shapes.size(),2);
    for (auto &shape:cut.result.value->shapes) EXPECT_EQ(area(shape),5000);
    std::cout<<"table digest "<<std::hex<<hash<<std::dec<<std::endl;
}

TEST(GKCommands, ShiftScaleAndParity)
{
    CancelToken token;
    uint64_t hash=0;
    for (auto [x,k]:{std::pair{0.,1.},std::pair{100000.,1.},std::pair{0.,.001}}) {
        auto operand=[&](std::vector<Subpath> v,FillRule f=FillRule::NonZero) {
            auto o=filled(std::move(v),f); o.to_kernel=Geom::Affine(k,0,0,k,x,x); return o;
        };
        auto a=rectangle(0,0,100,100);
        auto b=polygon({{0,0},{100,100},{0,100},{100,0}});
        auto tag=x?"move-":k==1?"unit-":"tiny-";
        auto test=[&](std::string name,Operand s,Operand t,double expected) {
            InputSet in{{s,t}};
            hash=(hash^commands(tag+name,in))*1099511628211ULL;
            auto r=boolean(in,BoolOp::Union,{},{},token);
            ASSERT_TRUE(r.result)<<r.result.detail;
            EXPECT_NEAR(area(*r.result.value),expected*k*k,expected*k*k*1.e-9+1.e-15);
        };
        test("partial",operand({a}),operand({rectangle(100,25,100,50)}),15000);
        test("duplicate",operand({a}),operand({a}),10000);
        test("circle",operand({circle(0,0,50)}),operand({circle(60,0,50)}),13471.487177941);
        auto blank=operand({rectangle(150,0,10,10)});
        for (auto f:{FillRule::NonZero,FillRule::EvenOdd}) {
            auto rule=f==FillRule::NonZero?"nz":"eo";
            test(rule,operand({b},f),blank,5100);
            test(std::string(rule)+"2",operand({b,b},f),blank,f==FillRule::NonZero?5100:100);
            InputSet mixed{{operand({b,b},f),operand({a},FillRule::EvenOdd)}};
            auto z=boolean(mixed,BoolOp::Intersection,{},{},token);
            ASSERT_TRUE(z.result)<<z.result.detail;
            EXPECT_NEAR(area(*z.result.value),f==FillRule::NonZero?5000*k*k:0,1.e-9);
        }
    }
    std::cout<<"scales digest "<<std::hex<<hash<<std::dec<<std::endl;
}

TEST(GKCommands, Provenance)
{
    CancelToken token;
    auto disk=circle(0,0,50);
    disk.nodes={Node::Smooth,Node::Auto,Node::Symmetric,Node::Smooth,Node::Smooth};
    auto r=boolean({{filled({disk}),filled({circle(0,0,50,true)})}},BoolOp::Union,{},{},token);
    ASSERT_TRUE(r.result)<<r.result.detail;
    auto &s=*r.result.value;
    ASSERT_EQ(s.contours.size(),1);
    auto &c=s.contours[0];
    ASSERT_EQ(c.edges.size(),4);
    EXPECT_EQ(c.sources.size(),8);
    Work w({},token);
    for (size_t i=0;i<c.edges.size();++i) {
        auto j=c.source_begin[i];
        ASSERT_EQ(c.source_begin[i+1],j+2);
        EXPECT_EQ(c.sources[j].operand,0); EXPECT_EQ(c.sources[j+1].operand,1);
        EXPECT_NE(c.sources[j].reversed,c.sources[j+1].reversed);
        auto seg=c.sources[j].segment;
        auto &g=s.geometry->at(c.edges[i].primitive);
        auto &old=disk.commands[seg];
        EXPECT_EQ(c.nodes[i],disk.nodes[seg]);
        for (int axis:{0,1}) EXPECT_EQ(std::bit_cast<uint64_t>(g.command.end[axis]),
                                       std::bit_cast<uint64_t>(old.end[axis]));
        auto arc=std::get<ArcTo>(g.command.controls);
        EXPECT_TRUE(arc.sweep && !arc.large_arc && arc.rx==50 && arc.ry==50 && arc.degrees==0)
            <<seg<<" "<<std::setprecision(17)<<arc.rx<<" "<<arc.ry<<" "<<arc.degrees<<" "<<arc.sweep
            <<" source=["<<c.sources[j].t0<<","<<c.sources[j].t1<<"] start "<<g.start<<" end "<<g.command.end
            <<" spans="<<c.spans.size()<<" splices="<<r.diagnostics.splices;
        auto ref=source_range(s.provenance,c.sources[j+1],Interval(.25),false,w);
        ASSERT_TRUE(ref)<<ref.detail;
        EXPECT_TRUE(ref.value->contains(.75));
    }
    auto lone=boolean({{filled({disk}),filled({rectangle(-2,-2,4,4)})}},BoolOp::Union,{},{},token);
    ASSERT_TRUE(lone.result);
    ASSERT_EQ(lone.result.value->contours.size(),1);
    EXPECT_EQ(lone.result.value->contours.front().edges.size(),4);
    EXPECT_EQ(lone.result.value->contours.front().nodes,std::vector<Node>(disk.nodes.begin(),disk.nodes.end()-1));
    auto d=filled({polygon({{0,0},{0x1p-32,0}},false)});
    d.cutter=true;
    auto a=make({{d}});
    ASSERT_TRUE(a.result);
    auto empty=request(*a.result.value);
    ASSERT_EQ(empty.result.status,Status::OkEmpty);
    auto view1=view(empty.result.value->provenance,w);
    ASSERT_TRUE(view1.result);
    EXPECT_GE(view1.result.value->vertices.front().links.size(),2);
    EXPECT_EQ(empty.diagnostics.collapses.size(),1);
}

TEST(GKCommands, SpliceAndFresh)
{
    CancelToken token;
    uint64_t hash=0;
    auto a=filled({rectangle(0,0,1,1)});
    for (double k:{0.,.25,.75,1.5,3.,16.}) {
        auto r=boolean({{a,filled({rectangle(0,1+k*0x1p-24,1,1)})}},BoolOp::Union,{},{},token);
        if (k==0 || k>=3) {
            ASSERT_TRUE(r.result)<<r.result.detail;
            EXPECT_EQ(r.result.value->contours.size(),k==0?1:2);
            for (auto &c:r.result.value->contours) EXPECT_EQ(c.edges.size(),4);
        } else EXPECT_TRUE(r.result || r.result.status==Status::Unsupported);
    }
    std::mt19937_64 rng(71521);
    for (int i=0;i<48;++i) {
        auto x=double(rng()%256),y=double(rng()%256),d=1+double(rng()%30);
        InputSet in{{filled({rectangle(x,y,d,d)}),filled({rectangle(x+d,y,d,d)})}};
        if (i%2) in.operands[1].paths[0].commands[0].end[1]+=1.e-10;
        auto m=make(in);
        ASSERT_TRUE(m.result)<<m.result.detail;
        auto r=request(*m.result.value),fresh=request(*m.result.value,Op::Unite,true);
        ASSERT_TRUE(r.result); ASSERT_TRUE(fresh.result)<<fresh.result.detail;
        EXPECT_EQ(digest(*r.result.value),digest(*fresh.result.value));
        EXPECT_EQ(fresh.diagnostics.revalidated,4)<<fresh.diagnostics.predicate;
        EXPECT_EQ(r.diagnostics.revalidated,i%2?4:0);
        EXPECT_EQ(r.diagnostics.splices,2);
        EXPECT_LE(r.diagnostics.simplification,r.diagnostics.used_eps/8);
        auto &s=r.result.value->shapes.front();
        auto &c=s.contours.front();
        EXPECT_EQ(c.edges.size(),4); EXPECT_EQ(c.spans.size(),6);
        EXPECT_EQ(c.span_vertices.size(),7);
        EXPECT_EQ(c.span_vertices.front(),c.span_vertices.back());
        EXPECT_NEAR(area(s),2*d*d,1.e-7);
        hash=(hash^digest(*r.result.value))*1099511628211ULL;
    }
    std::cout<<"delta digest "<<std::hex<<hash<<std::dec<<std::endl;
}

TEST(GKCommands, CurvedParentAndFeedback)
{
    CancelToken c;
    for (int kind=0;kind<3;++kind) {
        auto arch=polygon({{0,0},{100,0},{100,50},{0,50}});
        if (!kind) arch.commands[2].controls=Point(50,75);
        if (kind==1) arch.commands[2].controls=std::array{Point(70,70),Point(30,70)};
        if (kind==2) arch=circle(0,0,50);
        auto cutter=filled({polygon({{25,-100},{25,100}},false)});
        cutter.cutter=true;
        InputSet in{{filled({arch}),cutter}};
        auto m=make(in);
        ASSERT_TRUE(m.result)<<m.result.detail;
        auto r=request(*m.result.value);
        ASSERT_TRUE(r.result)<<r.result.detail;
        auto &s=r.result.value->shapes.front();
        EXPECT_EQ(s.contours.front().edges.size(),4)<<kind<<" "<<r.diagnostics.predicate;
        EXPECT_GT(r.diagnostics.revalidated,0);
        EXPECT_GT(s.contours.front().spans.size(),4);
        auto result=boolean({{feed(s),filled({rectangle(40,20,45,70)})}},BoolOp::Union,{},{},c);
        ASSERT_TRUE(result.result)<<result.result.detail;
        auto v=make({{feed(*result.result.value),filled({rectangle(-15,15,90,20)})}});
        ASSERT_TRUE(v.result)<<v.result.detail;
        auto split=request(*v.result.value,Op::Divide);
        ASSERT_TRUE(split.result)<<split.result.detail;
        EXPECT_GE(split.result.value->shapes.size(),2);
    }
}

TEST(GKCommands, CancellationLimitsAndProbes)
{
    InputSet in{{filled({rectangle(0,0,100,100)}),filled({rectangle(50,50,100,100)})}};
    auto a=make(in);
    ASSERT_TRUE(a.result);
    CancelToken token;
    for (Limits l:{Limits{.edges=0},Limits{.output_bytes=0},Limits{.bytes=0}}) {
        auto v=pathfinder(*a.result.value,Op::Unite,{},{},l,token);
        EXPECT_EQ(v.result.status,Status::LimitExceeded);
        EXPECT_FALSE(v.result.value);
    }
    token.cancel();
    EXPECT_EQ(pathfinder(*a.result.value,Op::Unite,{},{},{},token).result.status,Status::Cancelled);
    EXPECT_EQ(boolean(in,BoolOp::Union,{},{},token).result.status,Status::Cancelled);
    InputSet grid{{filled({})}};
    for (int i=0;i<240;++i) grid.operands[0].paths.push_back(rectangle(i%20*20,i/20*20,10,10));
    auto live=make(grid),audit=make(grid,{.full_samples=true});
    ASSERT_TRUE(live.result); ASSERT_TRUE(audit.result);
    EXPECT_EQ(live.diagnostics.unprobed_edges,720);
    EXPECT_EQ(audit.diagnostics.unprobed_edges,0);
    EXPECT_TRUE(live.diagnostics.unwitnessed_components.empty());
    EXPECT_EQ(make(grid,{.probe_edges=239}).result.status,Status::LimitExceeded);
    EXPECT_EQ(digest(*request(*live.result.value).result.value),digest(*request(*audit.result.value).result.value));
}

TEST(GKCommands, MovedEdgeEntersAnotherComponent)
{
    // Inject AFTER the motion check. A changed curve crosses a remote
    // ring even though its stored endpoint bits and incidence still agree.
    auto z=make({{filled({rectangle(0,0,10,10),rectangle(3,-8,4,3)})}});
    ASSERT_TRUE(z.result);
    auto &map=**z.result.value;
    CancelToken c;
    Work w({},c);
    Detail::Selection q(map,w);
    for (size_t h=0;h<map.t.sides.size();h+=2) q.rings.push_back({0,0,{h}});
    auto out=Detail::simplify(q,false);
    out.changed=true;
    Diagnostics d;
    Detail::delta(q,out,d);
    ASSERT_EQ(d.revalidated,8);
    auto &g=out.edges.front().geometry;
    ASSERT_EQ(g.start,Point(0,0));
    ASSERT_EQ(g.command.end,Point(10,0));
    g.command.controls=Point(5,-12);
    auto moved=Detail::checked([&]{Detail::delta(q,out,d);return true;});
    EXPECT_FALSE(moved);
    EXPECT_TRUE(moved.status==Status::Unsupported || moved.status==Status::NumericalFailure);
    auto original=request(*z.result.value);
    ASSERT_TRUE(original.result);
    EXPECT_EQ(area(original.result.value->shapes.front()),112);
}

TEST(GKCommands, AutomaticOnlyAndLocalFailure)
{
    CancelToken c;
    double eps=0x1p-24,h=eps/4;
    auto a=filled({rectangle(0,0,20,20)});
    auto b=filled({rectangle(20-h,20-2*h,10+h,10+2*h)});
    auto operation=[&](Tolerances t){return boolean({{a,b}},BoolOp::Union,t,{},c);};
    auto fixed=operation({.eps=eps});
    ASSERT_FALSE(fixed.result);
    EXPECT_EQ(fixed.diagnostics.doublings,0);
    EXPECT_EQ(fixed.diagnostics.stage,"strict map");
    auto enlarged=operation({});
    ASSERT_TRUE(enlarged.result)<<enlarged.result.detail;
    EXPECT_EQ(enlarged.diagnostics.doublings,1);
    EXPECT_EQ(enlarged.diagnostics.used_eps,2*eps);
    EXPECT_EQ(enlarged.diagnostics.requested_eps,0);
    EXPECT_LE(enlarged.diagnostics.perturbation,10*eps);
    // An unrelated conditional touch elsewhere cannot buy a retry.
    auto far=filled({circle(400,0,50),circle(500,0,50)});
    auto z=make({{a,b,far}});
    EXPECT_FALSE(z.result);
    EXPECT_EQ(z.diagnostics.stage,"strict map");
    EXPECT_EQ(z.diagnostics.retries,0);
    auto tiny=filled({polygon({{20-h,20},{30,20+h},{30,30},{20-h,30}})});
    auto stopped=boolean({{a,tiny}},BoolOp::Union,{},{},c);
    EXPECT_FALSE(stopped.result);
    EXPECT_EQ(stopped.diagnostics.doublings,3);
    EXPECT_EQ(stopped.diagnostics.used_eps,8*eps);
}

TEST(GKCommands, IndependentAreaIdentities)
{
    std::mt19937_64 generator(8282);
    CancelToken token;
    uint64_t hash=0;
    for (int i=0;i<64;++i) {
        double x=generator()%95,y=generator()%95,w=10+generator()%100,h=10+generator()%100;
        InputSet inputs{{filled({rectangle(0,0,100,100)}),filled({rectangle(x,y,w,h)},FillRule::EvenOdd)}};
        auto r=make(inputs);
        ASSERT_TRUE(r.result)<<r.result.detail;
        long double value[6]{};
        for (int j=0;j<6;++j) {
            auto z=request(*r.result.value,Op(j));
            ASSERT_TRUE(z.result)<<z.result.detail;
            hash=(hash^digest(*z.result.value))*1099511628211ULL;
            for (auto &s:z.result.value->shapes) value[j]+=area(s);
        }
        EXPECT_NEAR(value[0]+value[3],10000+w*h,1.e-8);
        EXPECT_NEAR(value[1]+value[3],10000,1.e-8);
        EXPECT_NEAR(value[2]+value[3],w*h,1.e-8);
        EXPECT_NEAR(value[4],value[0]-value[3],1.e-8);
        EXPECT_NEAR(value[0],value[5],1.e-8);
    }
    std::cout<<"identities digest "<<std::hex<<hash<<std::dec<<std::endl;
}
}
}
