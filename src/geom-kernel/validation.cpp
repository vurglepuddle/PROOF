// SPDX-License-Identifier: GPL-2.0-or-later
#include "face-detail.h"
#include <cmath>
#include <format>
#include <numeric>

namespace Proof::GK::Detail {
namespace {
using I=Interval;
// Enclose the running sum without widening the entire accumulated area
// once for every small edge. TwoSum recovers the exact rounding error.
struct Sum {
    double value=0;
    I residue;
    void add(I x) {
        double a=std::midpoint(x.lo,x.hi),z=value+a,b=z-value;
        double err=(value-(z-b))+(a-b);
        residue=residue+(x-I(a))+I(err);
        value=z;
    }
    I range() const {return I(value)+residue;}
};
struct Family {
    IPoint origin;
    Sum source,image;
    I length;
};
void areas(Scene const &s,Topology const &t,Diagnostics &d,Work &w)
{
    size_t n=s.in.operands.size();
    auto base=storage<size_t>(n+1,w);
    for (size_t i=0;i<n;++i) base[i+1]=base[i]+s.in.operands[i].paths.size();
    auto paths=storage<Family>(base.back(),w);
    for (size_t i=0;i<n;++i) for (size_t j=0;j<s.in.operands[i].paths.size();++j) {
        poll(w);
        auto &op=s.in.operands[i];
        paths[base[i]+j].origin=take(page_point(op.paths[j].start,op.to_kernel));
    }
    for (auto &z:s.p.segments) {
        auto &r=z.source;
        if (s.in.operands[r.operand].cutter) continue;
        auto &u=paths[base[r.operand]+r.path];
        u.source.add(integral(z,u.origin,w));
        if (auto &e=z.arc) {
            u.length=u.length+(take(norm(e->u))+take(norm(e->v)))*abs(e->theta_b-e->theta_a);
        } else for (unsigned i=0;i<z.degree;++i)
            u.length=u.length+take(norm(z.controls[i+1]-z.controls[i]));
    }
    // Independently sum boundary terms for the boolean face partitions.
    // Shared sides cancel. No boolean command or simplification is run.
    auto mask=[&](size_t f) {
        auto &v=t.cells[f].covering;
        return (!v.empty()?1:0) | (n && v.size()==n?2:0) |
               (v.size()==1 && v.front()==0?4:0) | (v.size()%2?8:0);
    };
    Sum area[4],boundary[4];
    auto weighted=storage<Sum>(n,w);
    for (size_t f=1;f<t.cells.size();++f) {
        auto a=t.cells[f].area;
        for (unsigned j=0;j<4;++j) if (mask(f)&(1<<j)) area[j].add(a);
        for (size_t i=0;i<n;++i) {
            poll(w);
            auto z=t.winding[f*n+i];
            if (z) weighted[i].add(a*I(double(z)));
        }
    }
    for (size_t i=0;i<s.e.parts.size();++i) {
        auto &seg=s.strict.exterior.segments[i];
        auto &e=s.b.edges[s.e.parts[i].edge];
        for (size_t j=e.begin;j<e.end;++j) {
            auto &r=s.b.members[j].source;
            if (s.in.operands[r.operand].cutter) continue;
            auto &u=paths[base[r.operand]+r.path];
            auto a=integral(seg,u.origin,w);
            u.image.add(r.reversed?-a:a);
        }
        int l=mask(t.sides[2*i].face),r=mask(t.sides[2*i+1].face);
        if (l==r) continue;
        auto a=integral(seg,{},w);
        for (int j=0;j<4;++j) if ((l^r)&(1<<j)) boundary[j].add(l&(1<<j)?a:-a);
    }
    for (int j=0;j<4;++j)
        if (!(area[j].range()-boundary[j].range()).contains(0))
            fail(Status::NumericalFailure,"boolean face decomposition");
    for (size_t i=0;i<n;++i) {
        Sum image;
        for (size_t j=base[i];j<base[i+1];++j) {
            poll(w);
            auto &u=paths[j];
            image.add(u.image.range());
            if (u.length.hi==0 && u.source.value==0 && u.image.value==0) continue;
            auto delta=abs(u.image.range()-u.source.range());
            auto cap=I(4)*I(d.perturbation)*I(u.length.hi);
            if (!delta.finite() || !(delta.hi<=cap.lo))
                throw Failure{Status::Unsupported,std::format("area residual {} exceeds {} on operand {} path {}",delta.hi,cap.lo,i,j-base[i])};
            d.area_residual=std::max(d.area_residual,delta.hi);
        }
        if (!(image.range()-weighted[i].range()).contains(0))
            fail(Status::NumericalFailure,"weighted face decomposition");
    }
}

double middle(I v) {return std::midpoint(v.lo,v.hi);}
void samples(Scene const &s,Topology const &t,Rays &r,Diagnostics &d,Work &w)
{
    auto &p=s.strict.exterior;
    auto &a=s.strict.disks.strands;
    size_t n=s.e.parts.size(),limit=std::min<size_t>(n,w.limits.probe_edges);
    if (limit<t.components.size()) fail(Status::LimitExceeded,"one diagnostic edge per component");
    if (!w.limits.full_samples) limit=std::min(limit,std::max<size_t>(192,t.components.size()));
    d.unprobed_edges=n-limit;
    // Reserve the first side of each component. Sample evenly in the
    // remaining ordered set, including all of it for a full audit.
    auto chosen=storage<unsigned char>(n,w);
    for (auto &c:t.components) chosen[c.start/2]=1;
    size_t extra=limit-t.components.size(),remaining=n-t.components.size(),phase=remaining/2;
    auto sum=storage<int64_t>(s.in.operands.size(),w);
    auto witnessed=storage<unsigned char>(t.components.size(),w);
    for (size_t i=0;i<n;++i) {
        poll(w);
        if (!chosen[i]) {
            phase+=extra;
            if (phase<remaining) continue;
            phase-=remaining;
        }
        auto &z=p.segments[i];
        double x=std::midpoint(a[2*i].inside,a[2*i+1].inside);
        auto q=take(evaluate(p,i,x,w));
        IPoint tangent;
        if (auto &e=z.arc) {
            auto sc=take(det_sincos(take(angle_at(*e,x))));
            tangent=(e->v*sc.cos-e->u*sc.sin)*(e->theta_b-e->theta_a);
        } else {
            auto v=z.first;
            for (unsigned k=z.degree;k>1;--k) for (unsigned l=0;l<k-1;++l)
                v[l]=v[l]*(I(1)-I(x))+v[l+1]*I(x);
            tangent=v[0];
        }
        double dx=middle(tangent.x),dy=middle(tangent.y),len=std::hypot(dx,dy);
        if (!take(norm(tangent)).positive() || !len) { d.unresolved+=8; continue; }
        auto check=[&](IPoint at,size_t count) {
            auto f=r.face(at);
            if (f==absent || !r.cast(at,true)) return false;
            std::fill(sum.begin(),sum.end(),0);
            for (auto &h:r.hits) {
                auto &ref=s.p.segments[h.segment].source;
                sum[ref.operand]+=h.sign; // bounded by three times the segment count
            }
            for (size_t k=0;k<sum.size();++k) {
                step<Cost::Candidate>(w);
                if (sum[k]!=t.winding[f*sum.size()+k])
                    throw Failure{Status::NumericalFailure,std::format("source winding in [{},{}] x [{},{}] operand {} face {}: {} vs {}",at.x.lo,at.x.hi,at.y.lo,at.y.hi,k,f,sum[k],t.winding[f*sum.size()+k])};
            }
            witnessed[t.sides[2*i].component]=1;
            d.compared+=count;
            return true;
        };
        for (double side:{1.,-1.}) {
            // Rounding proposes binary64 query points only. Prove one
            // ray family on the entire enclosing rectangle if possible.
            // Each origin still requires its own clearance certificate.
            IPoint pts[4],box;
            size_t count=0;
            for (double m:{4.,16.,64.,256.}) {
                Point at=Point(middle(q.x),middle(q.y))+Point(-dy/len,dx/len)*(d.perturbation*m*side);
                if (!r.clear(at,d.perturbation)) { ++d.skipped; continue; }
                pts[count]=vector_box(at);
                box=count?combined(box,pts[count]):pts[count];
                ++count;
            }
            if ((z.arc || z.degree>1) && count>1 && check(box,count)) continue;
            for (size_t k=0;k<count;++k) if (!check(pts[k],1)) ++d.unresolved;
        }
    }
    for (size_t i=0;i<witnessed.size();++i)
        if (!witnessed[i]) append(d.unwitnessed_components,i,w);
}
}

void validate(Scene const &s,Topology const &t,Rays &r,Diagnostics &d,Work &w)
{
    // Report a positive conservative P even for an exact identity. This
    // avoids zero-distance probes and a request for zero interval width
    // in the independent area check. This is within the admitted 5 eps.
    d.perturbation=std::max(s.e.perturbation,s.p.eps/64);
    d.compared=d.skipped=d.unresolved=0;
    d.area_residual=d.max_spread=0;
    d.unwitnessed_components.clear();
    d.collapses.clear();
    for (auto &drop:s.v.dropped) {
        poll(w);
        auto a=s.v.events.cuts[drop.first].at,b=s.v.events.cuts[drop.last].at;
        auto source=s.p.segments[a.segment].source;
        source.t0=a.t; source.t1=b.t;
        Collapse u{s.v.nodes[s.v.vertex[drop.first]].position,drop.radius,false,"dropped range",{}};
        append(u.sources,source,w);
        append(d.collapses,std::move(u),w);
    }
    d.max_shift=s.e.shift;
    d.drop_radius=s.e.dropped;
    for (auto &u:s.b.edges) d.max_spread=std::max(d.max_spread,u.spread);
    d.stage="area";
    areas(s,t,d,w);
    d.stage="samples";
    samples(s,t,r,d,w);
}
}
