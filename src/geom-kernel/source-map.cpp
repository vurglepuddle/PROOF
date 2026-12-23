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
    auto part=[&](Traversal r) {
        auto z=r.domain();
        return take(restrict_piece(p,{r.segment,z.lo,z.hi},w));
    };
    if (a.from>=a.to || b.from==b.to) fail(Status::Unsupported,"unproved pause restriction");
    auto x=part(a),y=part(b);
    bool reverse=b.from>b.to;
    double cap=(Interval(m->tube)+Interval(p.eps/32)).lo;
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
    fail(Status::Unsupported,"unproved restricted correspondence");
}
} // namespace Proof::GK
