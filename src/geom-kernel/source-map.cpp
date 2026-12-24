// SPDX-License-Identifier: GPL-2.0-or-later
#include "source-map.h"
#include "pair-detail.h"
#include "checked.h"

namespace Proof::GK {
namespace {
using namespace Detail;
using Form=Correspondence::Form;

Interval convert(Interval x,double a,double b,bool inverse)
{
    auto domain=Traversal{0,a,b}.domain();
    auto in=inverse?domain:Interval(0,1);
    if (!x.finite() || !in.contains(x.lo) || !in.contains(x.hi))
        fail(Status::InvalidInput,"source parameter outside edge");
    if (a==b) return inverse?Interval(0,1):domain;
    if (x.lo==x.hi) {
        if (x.lo==(inverse?a:0)) return Interval(inverse?0:a);
        if (x.lo==(inverse?b:1)) return Interval(inverse?1:b);
    }
    auto span=Interval(b)-Interval(a);
    auto y=inverse?take(divide(x-Interval(a),span)):Interval(a)+x*span;
    auto out=intersection(y,inverse?Interval(0,1):domain);
    if (!out.finite()) fail(Status::NumericalFailure,"unbounded source conversion");
    return out;
}

}

Result<Interval> source_range(Pieces const &p,SourceRef const &s,Interval x,bool inverse,Work &w)
{
    return checked([&] {
        step<Cost::Interval>(w);
        if (s.progress0!=0 || s.progress1!=1) {
            if (!(0<=s.progress0 && s.progress0<=s.progress1 && s.progress1<=1))
                fail(Status::InvalidInput,"source progress");
            SourceRef parent=s;
            parent.progress0=0; parent.progress1=1;
            if (!inverse) return take(source_range(p,parent,convert(x,s.progress0,s.progress1,false),false,w));
            auto y=intersection(Interval(s.progress0,s.progress1),take(source_range(p,parent,x,true,w)));
            if (y.is_empty()) return y;
            if (s.progress0==s.progress1) return Interval(0,1);
            return convert(y,s.progress0,s.progress1,true);
        }
        if (!(0<=s.t0 && s.t0<=s.t1 && s.t1<=1)) fail(Status::InvalidInput,"source range");
        double a=s.reversed?s.t1:s.t0,b=s.reversed?s.t0:s.t1;
        if (!s.map) return convert(x,a,b,inverse);
        auto c=s.map->a;
        if (s.map->b.from!=a || s.map->b.to!=b) fail(Status::InvalidInput,"source map orientation");
        if (inverse) return convert(take(mapped(p,s.map,x,true,w)),c.from,c.to,true);
        return take(mapped(p,s.map,convert(x,c.from,c.to,false),false,w));
    });
}

bool Detail::affine_pair(Pieces const &p,Relation const &m,Work &w)
{
    step<Cost::Interval>(w);
    switch (m->form) {
        case Form::Linear: return true;
        case Form::Reversed: case Form::Restricted: case Form::Transposed:
            return affine_pair(p,m->left,w);
        case Form::Projected: return aligned_lines(p,*m);
        default: return false;
    }
}

Relation Detail::atomic_map(Pieces const &p,Relation const &m,Traversal a,Traversal b,Work &w)
{
    if (a==m->a && b==m->b) return m;
    auto exact=restrict_map(p,m,a,b,w);
    if (exact || exact.status!=Status::Unsupported) return take(std::move(exact));

    // Both rounded cuts were validated at closure. For a shifted endpoint
    // reprove the entire new traversal, including any new end overhang.
    double cap=(Interval(m->tube)+Interval(p.eps/32)).lo;
    if (a.from==a.to || b.from==b.to) {
        auto fixed=a.from==a.to?a:b,moving=a.from==a.to?b:a;
        auto point=take(evaluate(p,fixed.segment,fixed.from,w));
        auto z=moving.domain();
        auto piece=take(restrict_piece(p,{moving.segment,z.lo,z.hi},w));
        double tube=0;
        for (auto q:piece.bounds.points()) tube=std::max(tube,take(norm(q-point)).hi);
        if (tube<=cap) return take(connector(a,b,tube,w));
        fail(Status::Unsupported,"unproved pause restriction");
    }
    auto part=[&](Traversal r) {
        auto z=r.domain();
        return take(restrict_piece(p,{r.segment,z.lo,z.hi},w));
    };
    if (a.from>=a.to) fail(Status::Unsupported,"reversed projection restriction");
    auto x=part(a),y=part(b);
    bool reverse=b.from>b.to;
    if (m->form==Form::Linear && !p.segments[a.segment].arc && !p.segments[b.segment].arc) {
        double tube=paired_controls(x.bounds,y.bounds,reverse);
        if (tube<=cap) return take(connector(a,b,tube,w));
    }
    if (m->form==Form::Projected) {
        // Both restrictions inherit strictly increasing projections. At
        // abscissa z pair clamp(z,L,R) with clamp(z,S,T). Min and max are
        // 1-Lipschitz in the sup norm, so the longitudinal difference is at
        // most max(|L-S|,|R-T|), even if the restrictions no longer overlap.
        // The two end pauses and their inverse images remain on the map.
        // This reproof never grants a new pair-cover proximity exit.
        auto tube=projection_tube(x,y,reverse,m->axis,false);
        if (tube && *tube<=cap)
            return take(correspondence({x.range,y.range,reverse,false,Pairing::Projection,m->axis,*tube},w));
    }
    // Componentwise clamp of the *original joint traversal*. At each
    // new end certify a point on it with one coordinate exact and the
    // whole other correction within eps/64 of the rounded end. Before
    // the start witness, both clamped coordinates lie in those corrections.
    // Likewise after the end witness (also covers reversed witness order).
    // Between witnesses, a component outside its new range lies between
    // that end and its witness, by monotonicity. Between witnesses both
    // displacements are <= delta. On either tail one coordinate is exact
    // and the other is within 2 delta of its witness via the rounded end.
    // Both cases cost at most 2 delta <= eps/32.
    auto correction=[&](double u,double v,bool inverse) {
        auto z=take(mapped(p,m,Interval(u),inverse,w));
        auto id=inverse?a.segment:b.segment;
        z=hull(z,Interval(v));
        if (z.lo==z.hi) return 0.;
        if (auto &arc=p.segments[id].arc;arc &&
            (abs(arc->theta_b-arc->theta_a)*Interval(z.width())).hi>=2)
            return std::numeric_limits<double>::infinity();
        auto q=take(evaluate(p,id,v,w));
        auto h=take(restrict_piece(p,{id,z.lo,z.hi},w));
        double r=0;
        for (auto x:h.bounds.points()) r=std::max(r,take(norm(q-x)).hi);
        return r;
    };
    auto error=[&](double u,double v) {
        auto r=correction(u,v,false);
        return r<=p.eps/64?r:correction(v,u,true);
    };
    double delta=std::max(error(a.from,b.from),error(a.to,b.to));
    double tube=(Interval(m->tube)+Interval(2*delta)).hi;
    if (delta<=p.eps/64 && tube<=cap) return take(clamped_map(m,a,b,tube,w));
    fail(Status::Unsupported,"unproved restricted correspondence");
}
} // namespace Proof::GK
