// SPDX-License-Identifier: GPL-2.0-or-later
#include "emit.h"
#include "arc-repair.h"
#include "event-detail.h"
#include "dd.h"
#include <2geom/bezier-curve.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace Proof::GK {
namespace {
using namespace Detail;
using I=Interval;
using Net=std::array<IPoint,4>;
bool identical(Point a,Point b)
{
    for (int i:{0,1}) if (std::bit_cast<uint64_t>(a[i])!=std::bit_cast<uint64_t>(b[i])) return false;
    return true;
}
Command const *original(InputSet const &in,SourceRef const &s,Point a,Point b)
{
    if (s.t0!=0 || s.t1!=1 || s.reversed || s.kind!=SourceKind::Original) return nullptr;
    auto &op=in.operands[s.operand];
    if (op.to_kernel!=Geom::Affine{}) return nullptr;
    auto &path=op.paths[s.path];
    auto &cmd=path.commands[s.segment];
    if (!identical(s.segment?path.commands[s.segment-1].end:path.start,a) || !identical(cmd.end,b))
        return nullptr;
    return &cmd;
}

bool translation(IPoint a,IPoint b,Point p,Point q)
{
    auto same=[](I x,I y,double u,double v) {
        if (x.lo!=x.hi || y.lo!=y.hi) return false;
        auto left=take(two_sum(u,-x.lo)),right=take(two_sum(v,-y.lo));
        return left.hi==right.hi && left.lo==right.lo;
    };
    return same(a.x,b.x,p[0],q[0]) && same(a.y,b.y,p[1],q[1]);
}

// The repaired real net and the stored net have the same degree. The
// convex hull of their differences bounds the error at every parameter.
double read_controls(Geom::BezierCurve const &curve,Net const &ideal,unsigned n,Primitive const &g)
{
    if (!identical(curve.initialPoint(),g.start) || !identical(curve.finalPoint(),g.command.end))
        fail(Status::Unsupported,"Bezier endpoint readback");
    double delta=0;
    for (unsigned i=0;i<=n;++i)
        delta=std::max(delta,distance(ideal[i],vector_box(curve.controlPoint(i))));
    return delta;
}

Emitted polynomial(Pieces const &p,Range r,size_t edge,Point a,Point b,Command const *reuse,Work &w)
{
    auto n=p.segments[r.segment].degree;
    auto controls=take(restrict_piece(p,r,w)).bounds;
    if (controls.count!=n+1) fail(Status::Unsupported,"point range survived contraction");
    auto &c=controls.controls;
    auto pa=vector_box(a),pb=vector_box(b);
    auto d=pa-c[0],e=pb-c[n];
    Movement cost{};
    cost.move=std::max(distance(pa,c[0]),distance(pb,c[n]));
    if (!(cost.move<=2*p.eps)) fail(Status::Unsupported,"endpoint move exceeds weld");
    // A zero-radius SVG source has already normalized to a line.
    bool copy=reuse && !std::holds_alternative<ArcTo>(reuse->controls);
    Primitive g{a,copy?*reuse:Command{b}};
    if (n==1) {
        cost.decoded=read_controls(Geom::LineSegment(a,b),{pa,pb},1,g);
    } else if (n==2 && translation(c[0],c[n],a,b)) {
        auto q=copy?c[1]:c[1]+d;
        if (!copy) g.command.controls=centre(q);
        auto h=std::get<Point>(g.command.controls);
        cost.arithmetic=distance(q,vector_box(h));
        cost.decoded=read_controls(Geom::QuadraticBezier(a,h,b),{pa,vector_box(h),pb},2,g);
    } else {
        IPoint h,k;
        if (n==2) {
            // Degree elevate, then move each new handle with its endpoint.
            auto f=take(divide(I(2),I(3)));
            h=pa+(c[1]-c[0])*f;
            k=pb+(c[1]-c[2])*f;
        } else {
            h=copy?c[1]:c[1]+d;
            k=copy?c[2]:c[2]+e;
        }
        if (!copy) g.command.controls=std::array{centre(h),centre(k)};
        auto [x,y]=std::get<std::array<Point,2>>(g.command.controls);
        auto u=vector_box(x),v=vector_box(y);
        cost.arithmetic=std::max(distance(h,u),distance(k,v));
        cost.decoded=read_controls(Geom::CubicBezier(a,x,y,b),{pa,u,v,pb},3,g);
    }
    return {g,edge,{0,1},cost,copy,{}};
}

struct Builder {
    InputSet const &in;
    Pieces const &p;
    Vertices const &v;
    Bundles const &b;
    Work &w;
    Emission out{};

    Point position(size_t id) const { return v.nodes[v.vertex[id]].position; }
    void include(IPoint x) {
        if (!x.x.finite() || !x.y.finite()) fail(Status::Unsupported,"nonfinite emitted geometry");
        out.magnitude=std::max({out.magnitude,abs(x.x).hi,abs(x.y).hi});
    }
    void store(Emitted part) {
        auto &cost=part.cost;
        cost.spread=b.edges[part.edge].spread;
        if (!(cost.spread<=2*p.eps)) fail(Status::Unsupported,"bundle spread exceeds weld");
        if (!(cost.arithmetic<=p.eps/16)) fail(Status::Unsupported,"repair arithmetic exceeds epsilon/16");
        if (!(cost.decoded<=p.eps/16))
            throw Failure{Status::Unsupported,std::format("stored discrepancy bound {} exceeds epsilon/16",cost.decoded)};
        for (double value:{cost.spread,cost.move,cost.arithmetic,cost.decoded})
            if (value!=0) cost.upper=cost.upper==0?value:up(cost.upper+value);
        if (!(cost.upper<=down(5*p.eps))) fail(Status::Unsupported,"movement exceeds 5 epsilon");
        out.perturbation=std::max(out.perturbation,cost.upper);
        auto &g=part.geometry;
        include(vector_box(g.start));
        include(vector_box(g.command.end));
        if (auto q=std::get_if<Point>(&g.command.controls)) include(vector_box(*q));
        if (auto h=std::get_if<std::array<Point,2>>(&g.command.controls))
            for (auto x:*h) include(vector_box(x));
        if (part.arc) {
            auto &r=out.arcs[*part.arc];
            for (auto e:{&r.svg,&r.cache}) {
                include(e->c); include(e->u); include(e->v);
                auto sc=take(det_sincos(hull(e->theta_a,e->theta_b)));
                include(e->c+e->u*sc.cos+e->v*sc.sin);
            }
        }
        if (out.magnitude>0x1p20 || take(numeric_floor(out.magnitude))>p.eps)
            fail(Status::Unsupported,"recheck emitted magnitude floor");
        append(out.parts,std::move(part),w);
    }
    void add(size_t edge,Member const &member) {
        auto a=v.events.cuts[member.first],z=v.events.cuts[member.last];
        Range r{a.at.segment,a.at.t,z.at.t};
        auto start=position(member.first),end=position(member.last);
        auto reuse=original(in,member.source,start,end);
        auto &arc=p.segments[r.segment].arc;
        if (!arc) {
            take(w.charge(Cost::Edge));
            store(polynomial(p,r,edge,start,end,reuse,w));
            return;
        }
        auto split=repair_arc(*arc,r,a.box,z.box,start,end,
                              reuse?std::get_if<ArcTo>(&reuse->controls):nullptr,p.eps,w);
        take(w.charge(Cost::Edge,split.count));
        for (unsigned i=0;i<split.count;++i) {
            auto &part=split.parts[i];
            if (!identical(part.geometry.start,i?out.parts.back().geometry.command.end:start) ||
                (i+1==split.count && !identical(part.geometry.command.end,end)))
                fail(Status::Unsupported,"arc part incidence");
            size_t index=out.arcs.size();
            append(out.arcs,part.readback,w);
            store({part.geometry,edge,part.progress,part.cost,split.reused,index});
        }
    }
    Emission build() {
        take(numeric_environment());
        out.magnitude=p.magnitude;
        take(w.reserve(b.edges.size()+1,sizeof(size_t)));
        out.begin.reserve(b.edges.size()+1);
        take(w.reserve(b.edges.size(),sizeof(Emitted)));
        out.parts.reserve(b.edges.size());
        // Retain the complete drop proof about the final carrier position,
        // including isolated vertices that have no emitted primitive.
        for (auto &d:v.dropped) {
            poll(w);
            out.dropped=std::max(out.dropped,d.radius);
        }
        for (auto &vertex:v.nodes) {
            poll(w);
            out.shift=std::max(out.shift,vertex.shift);
        }
        out.perturbation=std::max(out.dropped,out.shift);
        if (!(out.perturbation<=2*p.eps)) fail(Status::Unsupported,"vertex or drop exceeds weld");
        for (size_t i=0;i<b.edges.size();++i) {
            out.begin.push_back(out.parts.size());
            auto &member=b.members[b.edges[i].begin];
            try {
                add(i,member);
            } catch (Failure &f) { located(p,v.events.cuts[member.first],std::move(f)); }
        }
        out.begin.push_back(out.parts.size());
        poll(w);
        return std::move(out);
    }
};
}

Result<Emission> emit(InputSet const &in,Pieces const &p,Vertices const &v,Bundles const &b,Work &w)
{
    return checked([&] { return Builder{in,p,v,b,w}.build(); });
}

Result<IPoint> emitted_arc_point(Emission const &out,EdgeUse use,double t,Work &w)
{
    return checked([&] {
        take(numeric_environment());
        step<Cost::Interval>(w);
        if (use.primitive>=out.parts.size() || !(t>=0 && t<=1))
            fail(Status::InvalidInput,"emitted arc query");
        auto &part=out.parts[use.primitive];
        if (!part.arc) fail(Status::InvalidInput,"expected emitted arc");
        if (t==0 || t==1)
            return vector_box((t==0)!=use.reversed?part.geometry.start:part.geometry.command.end);
        auto e=out.arcs[*part.arc].svg;
        if (use.reversed) std::swap(e.theta_a,e.theta_b);
        return take(point_at(e,t));
    });
}

Result<Interval> emitted_source(Pieces const &p,Bundles const &b,Emission const &out,EdgeUse use,
                                size_t member,I x,bool inverse,Work &w)
{
    return checked([&] {
        take(numeric_environment());
        if (use.primitive>=out.parts.size()) fail(Status::InvalidInput,"unknown emitted primitive");
        auto &part=out.parts[use.primitive];
        auto &edge=b.edges[part.edge];
        if (member>=edge.end-edge.begin) fail(Status::InvalidInput,"unknown bundle member");
        auto &s=b.members[edge.begin+member].source;
        // Restrict the LOCAL progress axis, not the source bracket. This
        // composes a split and a reversal without losing a pause at a knot.
        auto [a,z]=part.progress;
        SourceRef local{0,0,0,0,a,z,use.reversed};
        if (!inverse)
            return take(source_range(p,s,take(source_range(p,local,x,false,w)),false,w));
        auto y=intersection(I(a,z),take(source_range(p,s,x,true,w)));
        return y.is_empty()?y:take(source_range(p,local,y,true,w));
    });
}
} // namespace Proof::GK
