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
    void check(Emitted &part) {
        auto &cost=part.cost;
        cost.spread=b.edges[part.edge].spread;
        if (!(cost.spread<=2*p.eps)) fail(Status::Unsupported,"bundle spread exceeds weld");
        if (!(cost.arithmetic<=p.eps/16)) fail(Status::Unsupported,"repair arithmetic exceeds epsilon/16");
        if (!(cost.decoded<=p.eps/16))
            throw Failure{Status::Unsupported,std::format("stored discrepancy bound {} exceeds epsilon/16",cost.decoded)};
        cost.upper=0;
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
    }
    void store(Emitted part) {
        check(part);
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
    Point *handle(size_t h) {
        auto &cmd=out.parts[h/2].geometry.command;
        if (auto q=std::get_if<std::array<Point,2>>(&cmd.controls)) return &(*q)[h%2];
        return std::get_if<Point>(&cmd.controls);
    }
    IPoint tangent(size_t h) {
        auto &g=out.parts[h/2];
        if (!g.arc) {
            auto &c=g.geometry;
            Point a=h%2?c.command.end:c.start;
            auto next=handle(h);
            return vector_box(next?*next:h%2?c.start:c.command.end)-vector_box(a);
        }
        auto &e=out.arcs[*g.arc].svg;
        auto sc=take(det_sincos(h%2?e.theta_b:e.theta_a));
        return (e.v*sc.cos-e.u*sc.sin)*(h%2?e.theta_a-e.theta_b:e.theta_b-e.theta_a);
    }
    void order(Contacts const &contacts) {
        if (v.events.conditional.empty()) return;
        constexpr size_t none=size_t(-1);
        take(w.reserve(v.vertex.size(),2*sizeof(size_t)));
        take(w.reserve(out.parts.size(),2*sizeof(int)));
        std::vector<size_t> strand(2*v.vertex.size(),none);
        std::vector<int> bias(2*out.parts.size());
        for (size_t i=0;i<b.edges.size();++i) {
            poll(w);
            auto &edge=b.edges[i];
            // A shared side has just one emitted tangent. Every
            // occurrence requests its order on that same end, with
            // reversed uses mapped to the opposite traversal.
            for (size_t j=edge.begin;j<edge.end;++j) {
                auto &m=b.members[j];
                auto rev=m.source.reversed;
                strand[2*m.first+rev]=2*out.begin[i];
                strand[2*m.last+!rev]=2*out.begin[i+1]-1;
            }
        }
        for (auto const &drop:v.dropped) strand[2*drop.last+1]=strand[2*drop.first+1];
        for (auto i=v.dropped.rbegin();i!=v.dropped.rend();++i) strand[2*i->first]=strand[2*i->last];
        // Only the proved convex-gap side can request a change. Along
        // increasing abscissa B is later iff side>0. Looking back
        // reverses that order. Never infer the side from rounded bits.
        auto pairs=[&](auto visit) {
            for (auto &l:v.events.links) {
                poll(w);
                if (l.kind!=LinkKind::T && l.kind!=LinkKind::R) continue;
                auto &s=contacts.stretches[l.evidence];
                auto &g=s.gap;
                bool fan=g.decision==Gap::Decision::Fan;
                if (l.kind==LinkKind::R && !(fan && g.curvature_lower>0)) continue;
                if ((!fan && g.decision!=Gap::Decision::Touch) || !g.side || !(g.curvature_lower>0))
                    fail(Status::InvalidInput,"missing touch proof");
                for (bool back:{false,true}) {
                    if (fan && back!=g.at_end) continue;
                    size_t a=strand[2*l.a+back],z=strand[2*l.b+(back!=(s.map->b.from>s.map->b.to))];
                    if (a==none || z==none) continue;
                    Point axis=back?-g.axis:g.axis;
                    if ((!fan && back)!=(g.side<0)) std::swap(a,z);
                    visit(a,z,vector_box(axis),g);
                }
            }
        };
        pairs([&](size_t a,size_t z,IPoint d,Gap const &g) {
            auto u=tangent(a),y=tangent(z);
            if (cross(u,y).positive() || g.minimum.negative()) return;
            if (!dot(u,d).positive() || !dot(y,d).positive()) return;
            for (auto id:{a,z}) {
                int direction=id==z?1:-1;
                auto &part=out.parts[id/2];
                if (part.arc) {
                    auto &arc=std::get<ArcTo>(part.geometry.command.controls);
                    direction*=arc.sweep!=(id%2!=0)?1:-1;
                } else if (!handle(id)) continue;
                auto &q=bias[part.arc?2*(id/2):id];
                // The middle ray of three ordered rays is requested in
                // both directions. Hold it fixed and move the outer rays.
                // The final pair pass must still prove every affected order.
                q=q && q!=direction?2:direction;
            }
        });
        for (auto &x:bias) if (x==2) x=0;
        auto changed=[&](size_t i) { return bias[2*i] || bias[2*i+1]; };
        for (size_t i=0;i<out.parts.size();++i) {
            poll(w);
            if (!changed(i)) continue;
            auto &part=out.parts[i];
            if (part.arc) bias_arc(part,out.arcs[*part.arc],bias[2*i],p.eps,w);
            else {
                // Bernstein convexity bounds the curve by the full control
                // motion. Charge both changes if a quadratic gets two
                // requests, then verify both orders on its single handle.
                for (size_t j:{2*i,2*i+1}) if (bias[j]) {
                    auto &control=*handle(j);
                    auto old=control;
                    auto h=old-(j%2?part.geometry.command.end:part.geometry.start);
                    control+=Point(-h[1],h[0])*(bias[j]*0x1p-42);
                    auto delta=take(norm(vector_box(control)-vector_box(old)));
                    part.cost.arithmetic=up(part.cost.arithmetic+delta.hi);
                }
                part.reused=false;
            }
            check(part);
            ++out.biased;
        }
        if (out.biased) pairs([&](size_t a,size_t z,IPoint d,Gap const &) {
            if (!changed(a/2) && !changed(z/2)) return;
            auto u=tangent(a),y=tangent(z);
            if (!dot(u,d).positive() || !dot(y,d).positive() || !cross(u,y).positive())
                located(w,p,v.events.cuts[b.members[b.edges[out.parts[a/2].edge].begin].first],
                        Failure{Status::Unsupported,"repaired source touch order"});
        });
    }
    Emission build(Contacts const *contacts) {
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
            } catch (Failure &f) { located(w,p,v.events.cuts[member.first],std::move(f)); }
        }
        out.begin.push_back(out.parts.size());
        poll(w);
        if (contacts) {
            try { order(*contacts); }
            catch (Failure const &) { w.site.order=true; throw; }
        }
        return std::move(out);
    }
};
}

Result<Emission> emit(InputSet const &in,Pieces const &p,Vertices const &v,Bundles const &b,Work &w,Contacts const *contacts)
{
    return checked([&] { return Builder{in,p,v,b,w}.build(contacts); });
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
