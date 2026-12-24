// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/emit.h"
#include "arc-reference.h"
#include "fixtures.h"
#include <2geom/elliptical-arc.h>
#include <iostream>

namespace {
using namespace Proof::GK;
using namespace GKTest;
constexpr double eps=0x1p-24;
using Handles=std::array<Point,2>;
struct Fixture {
    CancelToken token;
    Work w{{},token};
    InputSet in;
    Pieces p;
    Vertices v;
    Bundles b;
    // Exercise repair independently of contact detection. A single open
    // cutter has only its source endpoints. Supply known endpoint moves.
    void start(Point a,Command cmd,Geom::Affine matrix={},double tolerance=eps) {
        in.operands.push_back({{{a,{cmd},false,{}}},matrix,FillRule::NonZero,true,1});
        auto piece=make_pieces(in,tolerance,w);
        ASSERT_TRUE(piece) << piece.detail;
        p=std::move(*piece.value);
        auto vtx=vertices(p,{},{},w,{false});
        ASSERT_TRUE(vtx);
        v=std::move(*vtx.value);
        auto group=bundles(in,p,{},v,w);
        ASSERT_TRUE(group);
        b=std::move(*group.value);
        ASSERT_EQ(v.nodes.size(),2u);
        ASSERT_EQ(b.edges.size(),1u);
    }
    Result<Emission> move(Point a,Point z) {
        v.nodes[0].position+=a;
        v.nodes[1].position+=z;
        v.nodes[0].shift=Geom::L2(a);
        v.nodes[1].shift=Geom::L2(z);
        return emit(in,p,v,b,w);
    }
};

TEST(GKEmit, HandlesAndExactTranslation)
{
    Point a(0,0),b(9,0),c(3,6),d(7,-4),x(eps,0),y(0,eps/2);
    for (int degree:{1,2,3}) for (auto z:{x,y}) {
        Fixture f;
        Command cmd{b};
        if (degree==2) cmd.controls=c;
        if (degree==3) cmd.controls=Handles{c,d};
        ASSERT_NO_FATAL_FAILURE(f.start(a,cmd));
        auto result=f.move(x,z);
        ASSERT_TRUE(result) << result.detail;
        auto &e=result.value->parts.at(0);
        auto &out=e.geometry;
        EXPECT_EQ(out.start,a+x);
        EXPECT_EQ(out.command.end,b+z);
        EXPECT_FALSE(e.reused);
        EXPECT_LE(e.cost.arithmetic,eps/16);
        EXPECT_EQ(e.cost.decoded,0.);
        EXPECT_GE(e.cost.upper,eps);
        if (degree==1) EXPECT_EQ(out.command.controls.index(),0u);
        else if (degree==2 && z==x) EXPECT_EQ(std::get<Point>(out.command.controls),c+x);
        else {
            auto h=std::get<Handles>(out.command.controls);
            auto u=degree==3?c:Point(2,4),v=degree==3?d:Point(5,4);
            EXPECT_LE(Geom::L2(h[0]-(u+x)),e.cost.arithmetic);
            EXPECT_LE(Geom::L2(h[1]-(v+z)),e.cost.arithmetic);
        }
    }
}

TEST(GKEmit, LimitsAndGeneratedMagnitude)
{
    Fixture f;
    ASSERT_NO_FATAL_FAILURE(f.start({0,0},{{2,1},Point(65536,3)}));
    Limits l;
    l.edges=0;
    Work limited(l,f.token);
    EXPECT_EQ(emit(f.in,f.p,f.v,f.b,limited).status,Status::LimitExceeded);
    auto z=f.move({eps,0},{eps,0});
    EXPECT_EQ(z.status,Status::Unsupported);
    EXPECT_NE(z.detail.find("magnitude"),std::string::npos);
    EXPECT_NE(z.detail.find("command 0"),std::string::npos);
    f.token.cancel();
    EXPECT_EQ(emit(f.in,f.p,f.v,f.b,f.w).status,Status::Cancelled);
}

TEST(GKEmit, UnchangedAndShort)
{
    for (bool sweep:{false,true}) {
        Fixture f;
        ArcTo r{-50,50,360,false,sweep};
        ASSERT_NO_FATAL_FAILURE(f.start({50,0},{{0,50},r}));
        auto a=emit(f.in,f.p,f.v,f.b,f.w);
        ASSERT_TRUE(a) << a.detail;
        auto &part=a.value->parts.front();
        ASSERT_TRUE(part.reused);
        auto read=std::get<ArcTo>(part.geometry.command.controls);
        EXPECT_EQ(read.rx,-50);
        EXPECT_EQ(read.degrees,360);
        EXPECT_EQ(read.sweep,sweep);
        EXPECT_LE(part.cost.decoded,eps/16);
        Fixture g;
        ASSERT_NO_FATAL_FAILURE(g.start({1,0},{{1,0x1p-16},ArcTo{1,1,0,false,sweep}}));
        auto tiny=g.move({eps/2,0},{0,eps/2});
        ASSERT_TRUE(tiny) << tiny.detail;
        EXPECT_LE(tiny.value->parts[0].cost.decoded,eps/16);
    }
}

TEST(GKEmit, NativePolarSnapIsNotTheKernelCurve)
{
    Fixture f;
    ASSERT_NO_FATAL_FAILURE(f.start({50,0},{{0,50},ArcTo{50,50,0,false,true}}));
    auto em=emit(f.in,f.p,f.v,f.b,f.w);
    ASSERT_TRUE(em);
    Geom::EllipticalArc lib({50,0},50,50,0,false,true,{0,50});
    double t=0x1p-22;
    auto q=emitted_arc_point(*em.value,{0},t,f.w);
    ASSERT_TRUE(q);
    auto y=MP(50)*sin(acos(MP(-1))*t/2);
    contains(q.value->y,y);
    auto r=emitted_arc_point(*em.value,{0,true},1-t,f.w);
    ASSERT_TRUE(r);
    contains(r.value->y,y);
    // Characterize the pinned evaluator. A future lib2geom fix should
    // retire this assertion, never the high-precision comparison.
    EXPECT_GT(q.value->y.lo-lib.pointAt(t)[1],1.8e-5);
}

TEST(GKEmit, RotatedFlatCacheRefuses)
{
    Fixture f;
    ASSERT_NO_FATAL_FAILURE(f.start({50,0},{{0,.125},ArcTo{50,.125,0,true,false}},
                                    Geom::Affine(1,0,0,1,128,-64)));
    auto r=f.move({eps,0},{-eps/2,eps});
    EXPECT_EQ(r.status,Status::Unsupported);
    EXPECT_NE(r.detail.find("stored discrepancy"),std::string::npos) << r.detail;
    EXPECT_FALSE(r.value);
}

TEST(GKEmit, SingularAndReversed)
{
    for (double scale:{1.,1.25}) {
        Fixture f;
        Point p(.5*eps,0),q(0,eps);
        ASSERT_NO_FATAL_FAILURE(f.start(p,{q,ArcTo{.5*eps,eps,0,false,true}}));
        auto result=f.move({},(p-q)*scale);
        EXPECT_EQ(result.status,Status::Unsupported);
        EXPECT_NE(result.detail.find(scale==1?"collapsed":"reversed"),std::string::npos) << result.detail;
    }
}

struct V {
    MP x,y;
    V operator+(V const &v) const { return {x+v.x,y+v.y}; }
    V operator-(V const &v) const { return {x-v.x,y-v.y}; }
    V operator*(MP const &k) const { return {x*k,y*k}; }
    MP dot(V const &v) const { return x*v.x+y*v.y; }
    MP norm() const { return sqrt(dot(*this)); }
};
V mp(Point p) { return {p[0],p[1]}; }
V unit(ReferenceArc const &e,MP f)
{
    auto t=e.t0+e.delta*f;
    return {cos(t),sin(t)};
}
V sample(ReferenceArc const &e,MP f)
{
    auto u=unit(e,f);
    return {e.cx+e.ux*u.x+e.vx*u.y,e.cy+e.uy*u.x+e.vy*u.y};
}

// Independent 256-bit oracle. Evaluate the intended point displacement
// directly, then the file's SVG equations and the real cached ellipse.
void check_part(ReferenceArc const &src,bool circular,Emitted const &z,uint64_t &digest,double &worst)
{
    auto &g=z.geometry;
    auto r=std::get<ArcTo>(g.command.controls);
    auto out=reference({g.start,g.command.end,r.rx,r.ry,r.degrees,r.large_arc,r.sweep,{}});
    Geom::EllipticalArc lib(g.start,r.rx,r.ry,Geom::rad_from_deg(r.degrees),r.large_arc,r.sweep,g.command.end);
    auto m=lib.unitCircleTransform();
    auto a=sample(src,z.progress.from),b=sample(src,z.progress.to);
    auto p=mp(g.start),q=mp(g.command.end);
    for (int i=0;i<=16;++i) {
        MP t=MP(i)/16,f=MP(z.progress.from)+(MP(z.progress.to)-z.progress.from)*t;
        auto original=sample(src,f);
        V target;
        if (circular) {
            auto h=b-a,u=original-a,d=q-p;
            target=p+d*(u.dot(h)/h.dot(h))+V{-d.y,d.x}*((h.x*u.y-h.y*u.x)/h.dot(h));
        } else {
            auto base=unit(src,z.progress.from),h=unit(src,z.progress.to)-base;
            auto fraction=(unit(src,f)-base).dot(h)/h.dot(h);
            target=original+(p-a)*(MP(1)-fraction)+(q-b)*fraction;
        }
        MP theta=MP(lib.initialAngle().radians0())+(lib.sweep()?1:-1)*t*lib.angularExtent();
        V cache{m[4]+m[0]*cos(theta)+m[2]*sin(theta),m[5]+m[1]*cos(theta)+m[3]*sin(theta)};
        for (auto actual:{cache,sample(out,t)}) {
            auto error=(actual-target).norm();
            worst=std::max(worst,double(error));
            EXPECT_LE(error,MP(z.cost.decoded));
            EXPECT_LE((actual-original).norm(),MP(z.cost.upper));
        }
    }
    for (auto x:{r.rx,r.ry,r.degrees,g.start[0],g.start[1],g.command.end[0],g.command.end[1],
                 z.cost.move,z.cost.arithmetic,z.cost.decoded,z.cost.upper}) hash(digest,Interval(x));
}

TEST(GKEmit, RepairedArcsAgainstMultiprecision)
{
    uint64_t digest=0;
    double worst=0;
    for (bool sweep:{false,true}) for (bool reflected:{false,true}) for (int mode:{0,1,2}) {
        double ry=mode==0?50:mode==1?20:.125;
        double a=reflected?-1:1;
        Geom::Affine m(a,0,mode==1?.25:0,1,128,-64);
        ArcInput input{{50,0},{0,ry},50,ry,0,true,sweep,m};
        auto src=reference(input);
        Fixture f;
        ASSERT_NO_FATAL_FAILURE(f.start(input.start,{input.end,ArcTo{50,ry,0,true,sweep}},m));
        auto result=f.move({eps,0},mode==2?Point(eps,0):Point(-eps/2,eps));
        ASSERT_TRUE(result) << mode << ' ' << result.detail;
        auto &out=*result.value;
        ASSERT_EQ(out.parts.size(),4u);
        EXPECT_EQ(out.begin,(std::vector<size_t>{0,4}));
        for (size_t i=0;i<4;++i) {
            auto &z=out.parts[i];
            EXPECT_FALSE(z.reused);
            EXPECT_LE(z.cost.decoded,eps/16);
            EXPECT_LE(z.cost.upper,5*eps);
            auto &arc=std::get<ArcTo>(z.geometry.command.controls);
            EXPECT_EQ(arc.sweep,reflected?!sweep:sweep);
            if (mode==0) EXPECT_EQ(arc.rx,arc.ry);
            for (int axis:{0,1}) {
                auto prev=i?out.parts[i-1].geometry.command.end:f.v.nodes[0].position;
                EXPECT_EQ(bits(prev[axis]),bits(z.geometry.start[axis]));
                if (i==3) EXPECT_EQ(bits(z.geometry.command.end[axis]),bits(f.v.nodes[1].position[axis]));
            }
            auto query=[&](double x,bool inverse) {
                return emitted_source(f.p,f.b,out,{i,true},0,Interval(x),inverse,f.w);
            };
            double x=(i+.75)/4;
            EXPECT_TRUE(query(.25,false).value->contains(x));
            EXPECT_TRUE(query(x,true).value->contains(.25));
            EXPECT_TRUE(query(i?0:1,true).value->is_empty());
            check_part(src,mode==0,z,digest,worst);
        }
    }
    std::cout<<"emission digest "<<std::hex<<digest<<std::dec<<" max sampled error="<<worst<<std::endl;
}

TEST(GKEmit, OppositeSemicirclesRemainSynchronizedAfterSplit)
{
    Point a{4,0},b{-4,0};
    Subpath forward{a,{{b,ArcTo{4,4,0,false,true}}},false,{}};
    Subpath reverse{b,{{a,ArcTo{4,4,0,false,false}}},false,{}};
    InputSet in{{{{forward,reverse},{},FillRule::NonZero,true,0}}};
    CancelToken token;
    Work w({},token);
    auto p=make_pieces(in,eps,w);
    ASSERT_TRUE(p);
    // Antipodes, identical locus. Exact pairing u=1-t, no other cuts.
    Contacts c;
    Stretch s{};
    s.map=*Detail::connector({0,0,1},{1,1,0},0,w).value;
    c.stretches.push_back(s);
    auto v=vertices(*p.value,{},c,w);
    ASSERT_TRUE(v);
    auto groups=bundles(in,*p.value,c,*v.value,w);
    ASSERT_TRUE(groups) << groups.detail;
    auto &g=*groups.value;
    ASSERT_EQ(g.members.size(),2u);
    EXPECT_TRUE(g.members[1].source.reversed);
    EXPECT_EQ(g.weights[0].winding,0);
    auto result=emit(in,*p.value,*v.value,g,w);
    ASSERT_TRUE(result) << result.detail;
    auto &out=*result.value;
    ASSERT_EQ(out.parts.size(),2u);
    for (bool reversed:{false,true}) for (size_t j:{0u,1u}) {
        EdgeUse use{j,reversed};
        double t=(j+(reversed?.75:.25))/2;
        for (size_t m:{0u,1u}) {
            double u=m?1-t:t;
            auto f=emitted_source(*p.value,g,out,use,m,Interval(.25),false,w);
            ASSERT_TRUE(f);
            EXPECT_TRUE(f.value->contains(u));
            auto back=emitted_source(*p.value,g,out,use,m,Interval(u),true,w);
            ASSERT_TRUE(back);
            EXPECT_TRUE(back.value->contains(.25));
        }
    }
}

TEST(GKEmit, MandatoryArcBandStillRetries)
{
    // Reproduce the old seam configuration with exact coincident arcs.
    // At 2^-31 the chord is 0.614 epsilon, too long for a single drop.
    Subpath path{{50,0},{{{0,50},ArcTo{50,50,0,false,true}}},false,{}};
    InputSet in{{{{path,path},{},FillRule::NonZero,true,0}}};
    CancelToken token;
    Work w({},token);
    auto p=make_pieces(in,eps,w);
    ASSERT_TRUE(p);
    Contacts c;
    double end=0x1p-31;
    Stretch direct{},opposite{};
    direct.map=*Detail::connector({0,0,1},{1,0,1},0,w).value;
    opposite.map=*Detail::connector({0,0,end},{1,end,0},eps,w).value;
    c.stretches={direct,opposite};
    auto v=vertices(*p.value,{},c,w);
    ASSERT_TRUE(v) << v.detail;
    auto b=bundles(in,*p.value,c,*v.value,w);
    ASSERT_TRUE(b) << b.detail;
    auto out=emit(in,*p.value,*v.value,*b.value,w);
    ASSERT_TRUE(out) << out.detail;
    EXPECT_GT(out.value->dropped,eps/2);
    EXPECT_EQ(v.value->dropped.size(),4u);
}

TEST(GKEmit, CoincidentCopySeamAndDrops)
{
    auto circle=Fixtures::circle(0,0,50);
    InputSet in{{{{circle,circle,circle},{},FillRule::NonZero,false,0}}};
    CancelToken token;
    Work w({},token);
    auto p=make_pieces(in,eps,w);
    ASSERT_TRUE(p);
    auto cover=pair_cover(*p.value,w);
    ASSERT_TRUE(cover);
    auto c=contacts(*p.value,*cover.value,w);
    ASSERT_TRUE(c);
    auto v=vertices(*p.value,*cover.value,*c.value,w);
    ASSERT_TRUE(v) << v.detail;
    auto b=bundles(in,*p.value,*c.value,*v.value,w);
    ASSERT_TRUE(b);
    auto out=emit(in,*p.value,*v.value,*b.value,w);
    ASSERT_TRUE(out) << out.detail;
    EXPECT_EQ(out.value->parts.size(),4u);
    // A restricted tip witness can now drop much less than half epsilon.
    EXPECT_GT(out.value->dropped,0.);
    EXPECT_GE(out.value->perturbation,out.value->dropped);
    for (auto &drop:v.value->dropped) {
        auto a=v.value->events.cuts[drop.first],z=v.value->events.cuts[drop.last];
        auto piece=restrict_piece(*p.value,{a.at.segment,a.at.t,z.at.t},w);
        ASSERT_TRUE(piece);
        EXPECT_LE(piece.value->bounds.radius,eps/2);
        EXPECT_LE(drop.radius,2*eps);
    }
    for (auto &edge:b.value->edges) {
        EXPECT_EQ(edge.end-edge.begin,3u);
        EXPECT_EQ(b.value->weights[edge.weights_begin].winding,3);
    }
}
}
