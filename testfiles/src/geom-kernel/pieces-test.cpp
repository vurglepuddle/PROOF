// SPDX-License-Identifier: GPL-2.0-or-later
#include "fixtures.h"
#include "geometry-reference.h"
#include "reference.h"
#include "geom-kernel/api.h"
#include "geom-kernel/roots.h"
#include "geom-kernel/spatial-index.h"
#include <algorithm>
#include <iostream>
#include <numeric>

using namespace Proof::GK;
using namespace GKTest;
namespace F = GKTest::Fixtures;
namespace {
InputSet cutters(std::vector<Subpath> paths,Geom::Affine m={})
{
    return {{{std::move(paths),m,FillRule::NonZero,true,81}}};
}
constexpr double eps=0x1p-24;
bool covered(RootCover const &z,double t)
{
    for (unsigned i=0;i<z.count;++i) if (z.ranges[i].contains(t)) return true;
    return false;
}
MP lo(Interval a) { return MP(a.lo); }
MP hi(Interval a) { return MP(a.hi); }

// Independent support function checks on the actual hull, including oblique
// directions. Also test the distance to the first vertex enclosure.
void encloses(Bounds const &b,MP x,MP y)
{
    contains(b.box.x,x); contains(b.box.y,y);
    for (auto [a,d]:{std::pair{1,1},{1,-3},{-7,2},{3,11}}) {
        MP lower=1e10,upper=-1e10;
        for (auto v:b.points()) {
            MP l=(a>0?lo(v.x):hi(v.x))*a+(d>0?lo(v.y):hi(v.y))*d;
            MP h=(a>0?hi(v.x):lo(v.x))*a+(d>0?hi(v.y):lo(v.y))*d;
            if (l<lower) lower=l;
            if (h>upper) upper=h;
        }
        EXPECT_LE(lower,a*x+d*y); EXPECT_GE(upper,a*x+d*y);
    }
    auto o=b.controls[0];
    MP dx=std::max(MP(0),std::max(lo(o.x)-x,x-hi(o.x)));
    MP dy=std::max(MP(0),std::max(lo(o.y)-y,y-hi(o.y)));
    EXPECT_LE(dx*dx+dy*dy,MP(b.radius)*b.radius);
}
}

TEST(GKPieces, BracketsIncludeEndpointsEvenAndUncertainZeros)
{
    CancelToken c;
    Work w({},c);
    auto roots=[&](std::initializer_list<Interval> p) { return enclose_roots(p,32,w); };
    auto z=roots({Interval(1),Interval(-1),Interval(1)});
    ASSERT_TRUE(z); EXPECT_TRUE(covered(*z.value,.5)); EXPECT_FALSE(covered(*z.value,.1));
    z=roots({Interval(0),Interval(1),Interval(0)});
    ASSERT_TRUE(z); EXPECT_EQ(z.value->count,2u);
    EXPECT_TRUE(covered(*z.value,0)); EXPECT_TRUE(covered(*z.value,1));
    z=roots({Interval(),Interval(),Interval()});
    ASSERT_TRUE(z); EXPECT_TRUE(z.value->identically_zero); EXPECT_TRUE(covered(*z.value,.2));
    z=roots({Interval(-1.1,-.9),Interval(.9,1.1)});
    ASSERT_TRUE(z); EXPECT_TRUE(covered(*z.value,.45)); EXPECT_TRUE(covered(*z.value,.55));
    z=roots({Interval(-1),Interval(2)});
    ASSERT_TRUE(z); EXPECT_TRUE(covered(*z.value,1./3));
    EXPECT_LT(z.value->ranges[0].width(),1e-9);
    EXPECT_FALSE(roots({Interval::empty()}));
    Limits l; l.roots=1;
    Work small(l,c);
    std::array coeff{Interval(-1),Interval(1)};
    EXPECT_EQ(enclose_roots(coeff,8,small).status,Status::LimitExceeded);
}

TEST(GKPieces, RetractionsAndConstants)
{
    CancelToken c;
    Work w({},c);
    auto p=make_pieces(cutters({F::cubic({1,1},{1,1},{2,1},{2,1}),
                                F::cubic({1,1},{1,1},{1,1},{1,1}),
                                F::cubic({1,1},{1,1},{2,1},{2,2})},
                               Geom::Affine(.1,0,0,1,1.2,3)),eps,w);
    ASSERT_TRUE(p) << p.detail;
    auto v=restrict_piece(*p.value,{0,0,1},w);
    ASSERT_TRUE(v); EXPECT_EQ(v.value->directions.count,1u);
    EXPECT_TRUE(projects(v.value->directions,{1,0},Projection::HalfLength));
    EXPECT_FALSE(projects(v.value->directions,{-1,0},Projection::Strict));
    EXPECT_TRUE(v.value->first.x.contains(0));
    v=restrict_piece(*p.value,{1},w);
    ASSERT_TRUE(v); EXPECT_TRUE(v.value->point); EXPECT_EQ(v.value->bounds.count,1u);
    EXPECT_FALSE(find_axis(v.value->directions,Projection::Strict));
    v=restrict_piece(*p.value,{2,0,.125},w);
    ASSERT_TRUE(v); EXPECT_EQ(v.value->directions.count,2u);
    Directions d{{IPoint{Interval(0,1),Interval(0)}},1};
    EXPECT_FALSE(find_axis(d,Projection::Strict));
    d.generators[0]={Interval(1),Interval(2)};
    EXPECT_TRUE(projects(d,{1,0},Projection::Strict));
    EXPECT_FALSE(projects(d,{1,0},Projection::HalfLength));
}

TEST(GKPieces, FillClosureAndSourceIdentity)
{
    CancelToken c;
    Work w({},c);
    auto path=F::polygon({{0,0},{3,0},{3,1}},false);
    path.commands.insert(path.commands.begin(),{{0,0},ArcTo{2,3,0,true,false}});
    path.commands[1].controls=ArcTo{0,3,0,false,true};
    auto s=cutters({path});
    auto a=make_pieces(s,eps,w);
    ASSERT_TRUE(a); ASSERT_EQ(a.value->segments.size(),2u);
    EXPECT_EQ(a.value->segments[0].source.segment,1u);
    EXPECT_FALSE(a.value->segments[0].arc);
    for (bool cutter:{false,true}) {
        s.operands[0].cutter=cutter;
        s.operands[0].paths[0].closed=cutter;
        auto b=make_pieces(s,eps,w);
        ASSERT_TRUE(b); ASSERT_EQ(b.value->segments.size(),3u);
        auto const &ref=b.value->segments.back().source;
        EXPECT_EQ(ref.kind,SourceKind::ImplicitClose);
        EXPECT_EQ(ref.segment,3u); EXPECT_EQ(ref.tag,81u);
        Shape shape;
        shape.geometry=std::make_shared<std::vector<Primitive> const>(
            std::vector<Primitive>{{path.commands.back().end,{path.start}}});
        auto &contour=shape.contours.emplace_back();
        contour.kind=ContourKind::Open;
        contour.edges={{0}};
        contour.nodes={Node::Corner,Node::Corner};
        contour.span_begin={0,1}; contour.source_begin={0,1};
        contour.spans={{0,1}}; contour.sources={ref};
        EXPECT_TRUE(validate_shape(shape,s,w));
        auto open=s;
        open.operands[0].cutter=true;
        open.operands[0].paths[0].closed=false;
        EXPECT_FALSE(validate_shape(shape,open,w));
        auto plan=plan_pairs(*b.value,w);
        ASSERT_TRUE(plan); EXPECT_EQ(plan.value->pending.size(),3u);
    }
}

TEST(GKPieces, DenseQueueIsBounded)
{
    CancelToken c;
    Work w({},c);
    auto lines=make_pieces(cutters(std::vector<Subpath>(16,F::polygon({{0,0},{1,0}},false))),eps,w);
    ASSERT_TRUE(lines);
    auto p=plan_pairs(*lines.value,w);
    ASSERT_TRUE(p); EXPECT_EQ(p.value->pending.size(),120u);
    EXPECT_GE(w.counts().peak_queue,120u);
    Limits limits;
    limits.queue=64;
    Work small(limits,c);
    auto refused=plan_pairs(*lines.value,small);
    EXPECT_EQ(refused.status,Status::LimitExceeded);
    EXPECT_FALSE(refused.value);
}

TEST(GKPieces, LoopCuspAndInflectionHints)
{
    CancelToken c;
    Work w({},c);
    auto p=make_pieces(cutters({F::cubic({0,0},{3,4},{-2,4},{1,0}),
                                F::cubic({3,-1},{-1,1},{-1,-1},{3,1}),
                                F::cubic({0,0},{1,0},{2,1},{3,1})}),eps,w);
    ASSERT_TRUE(p);
    auto split=[&](size_t segment,double t) {
        for (auto const &v:p.value->initial)
            if (v.range.segment==segment && std::abs(v.range.b-t)<1e-8) return true;
        return false;
    };
    // x=16t^3-24t^2+9t. The two noncentral roots of x=1/2 share y.
    EXPECT_TRUE(split(0,(2-std::sqrt(3.))/4));
    EXPECT_TRUE(split(0,(2+std::sqrt(3.))/4));
    EXPECT_TRUE(split(1,.5));
    EXPECT_TRUE(split(2,.5));
    auto a=restrict_piece(*p.value,{2,.125,.25},w);
    auto b=restrict_piece(*p.value,{2,.75,.875},w);
    ASSERT_TRUE(a && b);
    EXPECT_TRUE(a.value->curvature_numerator.positive());
    EXPECT_TRUE(b.value->curvature_numerator.negative());
}

namespace {
// The diagonal leaves define a common exact partition on each source.
// Expand every cull and every pending product on those intervals. This also
// catches missing off-diagonal rectangles at arbitrary self-subdivision depth.
void check_partition(Pieces const &p,PairPlan const &plan,Work &w)
{
    auto d=plan.diagonal;
    std::sort(d.begin(),d.end(),[](auto const &a,auto const &b) {
        return std::pair{a.range.segment,a.range.a}<std::pair{b.range.segment,b.range.a};
    });
    size_t n=d.size(),i=0;
    ASSERT_LT(n,2048u);
    std::vector<unsigned> tiles(n*n);
    for (size_t id=0;id<p.segments.size();++id) {
        double t=0;
        while (i<n && d[i].range.segment==id) {
            auto r=d[i].range;
            ASSERT_EQ(t,r.a); ASSERT_LT(t,r.b);
            t=r.b;
            auto piece=restrict_piece(p,r,w);
            ASSERT_TRUE(piece);
            if (d[i].axis) {
                EXPECT_TRUE(projects(piece.value->directions,*d[i].axis,Projection::Strict));
            } else {
                auto width=distance_bounds(piece.value->bounds,piece.value->bounds);
                ASSERT_TRUE(width);
                EXPECT_LE(width.value->hi,d[i].upper);
                EXPECT_LE(d[i].upper,p.eps);
            }
            ++tiles[i*n+i];
            ++i;
        }
        ASSERT_EQ(t,1);
    }
    ASSERT_EQ(i,n);
    auto start=[&](Range r) {
        size_t k=0;
        while (k<n && !(d[k].range.segment==r.segment && d[k].range.a==r.a)) ++k;
        return k;
    };
    auto mark=[&](Range a,Range b) {
        size_t x=start(a),y=start(b);
        ASSERT_LT(x,n); ASSERT_LT(y,n);
        for (size_t j=x;j<n && d[j].range.segment==a.segment && d[j].range.a<a.b;++j) {
            ASSERT_LE(d[j].range.b,a.b);
            for (size_t k=y;k<n && d[k].range.segment==b.segment && d[k].range.a<b.b;++k) {
                ASSERT_LE(d[k].range.b,b.b);
                ++tiles[j*n+k]; ++tiles[k*n+j];
            }
        }
    };
    for (auto pair:plan.pending) mark(pair.first,pair.second);
    for (auto culled:plan.culls) {
        auto const &a=plan.nodes[culled.first],&b=plan.nodes[culled.second];
        ASSERT_GT(culled.gap,p.eps/2);
        for (size_t j=a.begin;j<a.end;++j) for (size_t k=b.begin;k<b.end;++k) {
            auto const &v=p.initial[plan.order[j]],&u=p.initial[plan.order[k]];
            auto x=v.bounds.box,y=u.bounds.box;
            MP separation=std::max({lo(x.x)-hi(y.x),lo(y.x)-hi(x.x),lo(x.y)-hi(y.y),lo(y.y)-hi(x.y)});
            ASSERT_GE(separation,MP(culled.gap));
            mark(v.range,u.range);
        }
    }
    EXPECT_TRUE(std::all_of(tiles.begin(),tiles.end(),[](unsigned t) { return t==1; }));
}
}

TEST(GKPieces, FullPairPartition)
{
    CancelToken c;
    Work w({},c);
    uint64_t digest=0;
    for (auto shift:{0.,100000.,0x1p20-10}) {
        double e=shift==0?eps:shift==100000?2*eps:16*eps;
        auto p=make_pieces(cutters(F::cover(e),Geom::Affine(1,0,0,1,shift,-shift)),e,w);
        ASSERT_TRUE(p) << p.detail;
        auto plan=plan_pairs(*p.value,w);
        ASSERT_TRUE(plan) << plan.detail;
        ASSERT_FALSE(plan.value->culls.empty());
        check_partition(*p.value,*plan.value,w);
        for (auto const &entry:plan.value->culls) {
            GKTest::hash(digest,Interval(entry.gap));
            GKTest::hash(digest,Interval(double(entry.first)));
            GKTest::hash(digest,Interval(double(entry.second)));
        }
        for (auto const &pair:plan.value->pending) {
            for (auto r:{pair.first,pair.second}) {
                GKTest::hash(digest,Interval(double(r.segment)));
                GKTest::hash(digest,{r.a,r.b});
            }
        }
    }
    std::cout<<"partition digest "<<std::hex<<digest<<std::dec<<'\n';
}

TEST(GKPieces, SelfProductReturnsAndExhaustion)
{
    CancelToken c;
    Work w({},c);
    auto p=make_pieces(cutters({F::parabola(-1,1),F::cubic({0,0},{1,0},{-1,0},{0,0}),
                                F::cubic({3,-1},{-1,1},{-1,-1},{3,1}),
                                F::cubic({0,0},{3,4},{-2,4},{1,0})}),eps,w);
    ASSERT_TRUE(p);
    // Bypass optional hints to force all self tests on whole primitives.
    p.value->initial.clear();
    for (size_t i=0;i<p.value->segments.size();++i) {
        auto full=restrict_piece(*p.value,{i},w);
        ASSERT_TRUE(full);
        if (i>0) EXPECT_FALSE(find_axis(full.value->directions,Projection::Strict));
        p.value->initial.push_back(*full.value);
    }
    auto plan=plan_pairs(*p.value,w);
    ASSERT_TRUE(plan) << plan.detail;
    EXPECT_TRUE(std::any_of(plan.value->diagonal.begin(),plan.value->diagonal.end(),
                            [](auto const &d) { return !d.axis && d.range.depth>0; }));
    check_partition(*p.value,*plan.value,w);
    for (int i=0;i<5;++i) {
        Limits l;
        if (i==0) l.bytes=1;
        if (i==1) l.depth=1;
        if (i==2) l.candidates=1;
        if (i==3) l.pairs=1;
        if (i==4) l.queue=1;
        Work small(l,c);
        auto fail=plan_pairs(*p.value,small);
        EXPECT_EQ(fail.status,Status::LimitExceeded);
        EXPECT_FALSE(fail.value);
    }
    c.cancel();
    EXPECT_EQ(plan_pairs(*p.value,w).status,Status::Cancelled);
    EXPECT_EQ(make_pieces({},eps,w).status,Status::Cancelled);
}

TEST(GKPieces, SparseIndexUsesBlockCulls)
{
    CancelToken c;
    Work w({},c);
    std::vector<Subpath> lines;
    for (int i=0;i<4096;++i) lines.push_back(F::polygon({{2.*i,0},{2.*i+1,0}},false));
    auto p=make_pieces(cutters(std::move(lines)),eps,w);
    ASSERT_TRUE(p);
    auto plan=plan_pairs(*p.value,w);
    ASSERT_TRUE(plan);
    EXPECT_TRUE(plan.value->pending.empty());
    EXPECT_EQ(plan.value->diagonal.size(),4096u);
    EXPECT_EQ(plan.value->culls.size(),4095u);
    EXPECT_LT(w.counts().candidates,4*4096u);
}

TEST(GKPieces, WorkspaceAndFloor)
{
    CancelToken c;
    Work w({},c);
    for (double x:{-0x1p20,0x1p20}) {
        auto s=cutters({F::polygon({{0,0},{x,0}},false)});
        EXPECT_EQ(make_pieces(s,eps,w).status,Status::Unsupported);
        EXPECT_TRUE(make_pieces(s,0x1p-20,w));
        s.operands[0].paths[0].commands[0].end[0]=x<0?down(x):up(x);
        EXPECT_EQ(make_pieces(s,0x1p-20,w).status,Status::InvalidInput);
    }
    Subpath a{{0,0},{{{2,0},ArcTo{512,512,0,true,false}}},false,{}};
    EXPECT_FALSE(make_pieces(cutters({a},Geom::Affine(1,0,0,1,0x1p20-10,0)),0x1p-20,w));
    EXPECT_FALSE(make_pieces(cutters({a},Geom::Affine(1,0,0,1,65530,0)),eps,w));
    EXPECT_TRUE(make_pieces(cutters({a},Geom::Affine(1,0,0,1,65530,0)),2*eps,w));
    EXPECT_EQ(bisect({0,down(1),1},w).status,Status::NumericalFailure);
}

TEST(GKPieces, ReflectedEllipsesAcrossQuadrants)
{
    CancelToken c;
    Work w({},c);
    for (bool sweep:{false,true}) {
        Subpath a{{5,0},{{{0,sweep?-3.:3.},ArcTo{5,3,0,true,sweep}}},false,{}};
        auto p=make_pieces(cutters({a},Geom::Affine(2,1,.5,-1,100000,100000)),2*eps,w);
        ASSERT_TRUE(p) << p.detail;
        ASSERT_GE(p.value->initial.size(),3u);
        EXPECT_FALSE(restrict_piece(*p.value,{0},w));
        double last=0;
        MP rate=acos(MP(-1))*3/2*(sweep?1:-1);
        for (auto const &piece:p.value->initial) {
            auto r=piece.range;
            EXPECT_EQ(r.a,last); EXPECT_LT(r.a,r.b);
            last=r.b;
            EXPECT_LT(abs(rate*(MP(r.b)-r.a)),2);
            EXPECT_EQ(piece.directions.count,2u);
            contains(piece.curvature_numerator,MP(-37.5)*rate*rate*rate);
            for (int i=1;i<16;++i) {
                MP t=MP(r.a)+(MP(r.b)-r.a)*i/16;
                MP cs=cos(rate*t),sn=sin(rate*t);
                MP x=10*cs+MP(1.5)*sn,y=5*cs-3*sn;
                encloses(piece.bounds,x+100000,y+100000);
                contains(piece.first.x,rate*(MP(1.5)*cs-10*sn));
                contains(piece.first.y,rate*(-3*cs-5*sn));
                contains(piece.second.x,-rate*rate*x);
                contains(piece.second.y,-rate*rate*y);
            }
        }
        EXPECT_EQ(last,1);
    }
}

TEST(GKPieces, CubicHullsAndSourceDerivatives)
{
    CancelToken c;
    Work w({},c);
    uint64_t digest=0;
    for (int seed:{11,83}) {
        std::mt19937_64 g(seed);
        for (int i=0;i<48;++i) {
            auto s=F::random_cubic(g);
            auto p=make_pieces(cutters({s}),eps,w);
            ASSERT_TRUE(p) << p.detail;
            auto const &cmd=s.commands.front();
            auto [b,d]=std::get<std::array<Point,2>>(cmd.controls);
            Ref::Controls exact;
            for (auto q:{s.start,b,d,cmd.end}) exact.push_back({q[0],q[1]});
            double last=0;
            for (auto const &part:p.value->initial) {
                EXPECT_EQ(last,part.range.a);
                last=part.range.b;
                auto ranges=bisect(part.range,w);
                ASSERT_TRUE(ranges);
                for (auto r:*ranges.value) {
                    auto sub=restrict_piece(*p.value,r,w);
                    ASSERT_TRUE(sub);
                    auto const &v=*sub.value;
                    GKTest::hash(digest,{r.a,r.b});
                    GKTest::hash(digest,v.bounds.box.x);
                    GKTest::hash(digest,v.bounds.box.y);
                    for (int j=0;j<=4;++j) {
                        Ref::Q t=Ref::Q(r.a)+(Ref::Q(r.b)-r.a)*j/4;
                        auto pt=Ref::evaluate(exact,t);
                        encloses(v.bounds,pt.x.convert_to<MP>(),pt.y.convert_to<MP>());
                        MP u=t.convert_to<MP>();
                        for (int k:{0,1}) {
                            MP a=s.start[k],e=cmd.end[k];
                            MP d0=3*(b[k]-a),d1=3*(MP(d[k])-b[k]),d2=3*(e-d[k]);
                            contains(k?v.first.y:v.first.x,d0*(1-u)*(1-u)+2*d1*u*(1-u)+d2*u*u);
                            contains(k?v.second.y:v.second.x,2*((d1-d0)*(1-u)+(d2-d1)*u));
                        }
                    }
                }
            }
            EXPECT_EQ(last,1);
        }
    }
    std::cout<<"piece digest "<<std::hex<<digest<<std::dec<<'\n';
}

TEST(GKPieces, ProjectedDistanceAndThreshold)
{
    CancelToken c;
    Work w({},c);
    auto p=make_pieces(cutters({F::polygon({{0,0},{1,1}},false),
                                F::polygon({{0,.5},{1,1.5}},false)}),eps,w);
    ASSERT_TRUE(p);
    auto const &a=p.value->initial[0].bounds,&b=p.value->initial[1].bounds;
    EXPECT_EQ(box_gap(a.box,b.box),0);
    std::array axes{Point(3,-3)};
    auto d=distance_bounds(a,b,axes);
    ASSERT_TRUE(d);
    EXPECT_GT(d.value->lo,.35);
    contains(*d.value,MP(.5)/sqrt(MP(2)));
    contains(*d.value,sqrt(MP(3.25)));
    // Strict > only. The equality belongs to the pending list.
    for (double t:{.125,.5,.75,1.,2.,16.}) {
        auto lines=make_pieces(cutters({F::polygon({{0,0},{1,0}},false),
                                       F::polygon({{0,t*eps},{1,t*eps}},false)}),eps,w);
        ASSERT_TRUE(lines);
        auto plan=plan_pairs(*lines.value,w);
        ASSERT_TRUE(plan);
        EXPECT_EQ(plan.value->pending.size(),t<=.5?1u:0u);
        EXPECT_EQ(plan.value->culls.size(),t>.5?1u:0u);
    }
}
