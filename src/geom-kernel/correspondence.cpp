// SPDX-License-Identifier: GPL-2.0-or-later
#include "correspondence.h"
#include "pair-detail.h"
#include "checked.h"
#include "dd.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;
using Form=Correspondence::Form;
Traversal flipped(Traversal r) { return {r.segment,r.to,r.from}; }
bool valid(Traversal r) { return r.domain().lo>=0 && r.domain().hi<=1 && r.domain().finite(); }
Relation make(Correspondence m,Work &w)
{
    step<Cost::Interval>(w);
    if (!valid(m.a) || !valid(m.b) || !std::isfinite(m.tube) || m.tube<0)
        fail(Status::InvalidInput,"map domain or tube");
    if (m.left) m.depth=1+std::max(m.left->depth,m.right?m.right->depth:0u);
    if (m.depth>64) fail(Status::LimitExceeded,"map expression depth");
    take(w.charge(Cost::Map));
    take(w.reserve(1,sizeof(Correspondence)+4*sizeof(void *)));
    return std::make_shared<Correspondence const>(std::move(m));
}
bool fits(Traversal outer,Traversal inner)
{
    return valid(inner) && outer.segment==inner.segment &&
           outer.domain().contains(inner.from) && outer.domain().contains(inner.to) &&
           (inner.from==inner.to || (inner.from<inner.to)==(outer.from<outer.to));
}

double exact_difference(double a,double b)
{
    auto s=take(two_sum(a,-b));
    if (s.lo) fail(Status::Unsupported,"inexact restriction parameter");
    return s.hi;
}

// Re-evaluate a proposed interior projection cut with bounded expansion
// arithmetic. Only exact equality proves the pair. A containing interval
// never suffices. A strict mismatch may still be an endpoint pause.
std::optional<DD> projection(Pieces const &p,Traversal r,double t,Point axis)
{
    auto const &s=p.segments.at(r.segment);
    if (s.arc && t!=0 && t!=1) return {};
    DD sum;
    for (int j:{0,1}) {
        std::array<DD,4> q{};
        for (unsigned i=0;i<=s.degree;++i) {
            auto v=j?s.controls[i].y:s.controls[i].x;
            if (v.lo!=v.hi) return {};
            q[i]=DD{v.lo};
        }
        for (unsigned n=s.degree;n;--n) for (unsigned i=0;i<n;++i) {
            auto delta=take(dd_add(q[i+1],negate(q[i])));
            q[i]=take(dd_add(q[i],take(dd_multiply(delta,DD{t}))));
        }
        sum=take(dd_add(sum,take(dd_multiply(q[0],DD{axis[j]}))));
    }
    return sum;
}
bool knot(Pieces const &p,Relation const &m,double x,double y,Work &w)
{
    step<Cost::Interval>(w);
    auto a=m->a,b=m->b;
    if ((a.from==x && b.from==y) || (a.to==x && b.to==y)) return true;
    if (!a.domain().contains(x) || !b.domain().contains(y)) return false;
    switch (m->form) {
        case Form::Joined: return knot(p,m->left,x,y,w) || knot(p,m->right,x,y,w);
        case Form::Transposed: return knot(p,m->left,y,x,w);
        case Form::Restricted: case Form::Reversed: return knot(p,m->left,x,y,w);
        case Form::Projected: {
            if (a.segment>=p.segments.size() || b.segment>=p.segments.size()) return false;
            auto u=projection(p,a,x,m->axis),v=projection(p,b,y,m->axis);
            if (!u || !v) return false;
            auto d=enclosure(take(dd_add(*u,negate(*v))));
            if (d.lo==0 && d.hi==0) return true;
            // When A is ahead in x, it is held at its start or B at its end.
            return (d.positive() && (x==a.from || y==b.to)) ||
                   (d.negative() && (y==b.from || x==a.to));
        }
        case Form::Bracketed:
            for (auto k:m->block->knots)
                if (k.x.lo==x && k.x.hi==x && k.y.lo==y && k.y.hi==y) return true;
            return false;
        case Form::Linear: {
            auto u=take(two_product(exact_difference(x,a.from),exact_difference(b.to,b.from)));
            auto v=take(two_product(exact_difference(y,b.from),exact_difference(a.to,a.from)));
            return u.hi==v.hi && u.lo==v.lo;
        }
        default: return false;
    }
}
Interval linear(Traversal a,Traversal b,Interval t)
{
    if (a.from==a.to) return b.domain();
    if (t.lo==t.hi && t.lo==a.from) return Interval(b.from);
    if (t.lo==t.hi && t.lo==a.to) return Interval(b.to);
    auto u=take(divide(t-Interval(a.from),Interval(a.to)-Interval(a.from)));
    return intersection(b.domain(),Interval(b.from)+u*(Interval(b.to)-Interval(b.from)));
}
Interval query(Pieces const &p,Relation const &m,Interval t,bool inverse,Work &w)
{
    step<Cost::Interval>(w);
    auto a=inverse?m->b:m->a,b=inverse?m->a:m->b;
    t=intersection(t,a.domain());
    if (t.is_empty()) return t;
    switch (m->form) {
        case Form::Linear: return linear(a,b,t);
        case Form::Bracketed: {
            // Brackets may overlap. Exclude only knots definitely to
            // one side, keeping both neighbours and the whole plateau.
            auto const &v=m->block->knots;
            auto x=[&](MapKnot k){return inverse?k.y:k.x;};
            auto y=[&](MapKnot k){return inverse?k.x:k.y;};
            auto lo=std::lower_bound(v.begin(),v.end(),t.lo,[&](auto k,double u){return x(k).hi<u;});
            auto hi=std::upper_bound(v.begin(),v.end(),t.hi,[&](double u,auto k){return u<x(k).lo;});
            if (lo!=v.begin()) --lo;
            if (hi==v.end()) --hi;
            return Interval(y(*lo).lo,y(*hi).hi);
        }
        case Form::Joined:
            return hull(query(p,m->left,t,inverse,w),query(p,m->right,t,inverse,w));
        case Form::Composed: {
            // At shared pauses traverse the first child, then the second.
            // Relational composition encloses even simultaneous plateaus.
            auto u=query(p,inverse?m->right:m->left,t,inverse,w);
            return query(p,inverse?m->left:m->right,u,inverse,w);
        }
        case Form::Transposed: return query(p,m->left,t,!inverse,w);
        case Form::Clamped: {
            // A clamp pulls either boundary value back to the entire
            // corresponding tail of the parent, in either orientation.
            auto outer=(inverse?m->left->b:m->left->a).domain();
            if (t.lo==a.domain().lo) t.lo=outer.lo;
            if (t.hi==a.domain().hi) t.hi=outer.hi;
            auto y=query(p,m->left,t,inverse,w);
            if (!y.finite()) fail(Status::NumericalFailure,"clamped image");
            auto z=b.domain();
            return {std::clamp(y.lo,z.lo,z.hi),std::clamp(y.hi,z.lo,z.hi)};
        }
        case Form::Reversed: case Form::Restricted:
            return intersection(b.domain(),query(p,m->left,t,inverse,w));
        case Form::Projected: {
            auto d=vector_box(m->axis);
            auto x=[&](double u) { return dot(take(evaluate(p,a.segment,u,w)),d); };
            auto band=hull(x(t.lo),x(t.hi));
            // A held start or end pairs with the entire overhang of B.
            if (t.contains(a.from)) band=hull(band,dot(take(evaluate(p,b.segment,b.from,w)),d));
            if (t.contains(a.to)) band=hull(band,dot(take(evaluate(p,b.segment,b.to,w)),d));
            return invert(p,b,d,band,w);
        }
    }
    fail(Status::InvalidInput,"map form");
}
}

bool Detail::aligned_lines(Pieces const &p,Correspondence const &m)
{
    auto &a=p.segments[m.a.segment],&b=p.segments[m.b.segment];
    if (a.arc || b.arc || a.degree!=1 || b.degree!=1) return false;
    for (bool end:{false,true}) {
        auto x=projection(p,m.a,end?m.a.to:m.a.from,m.axis);
        auto y=projection(p,m.b,end?m.b.to:m.b.from,m.axis);
        if (!x || !y) return false;
        auto d=enclosure(take(dd_add(*x,negate(*y))));
        if (d.lo!=0 || d.hi!=0) return false;
    }
    return true;
}

Interval Detail::invert(Pieces const &p,Traversal r,IPoint d,Interval x,Work &w,IPoint const *first)
{
    if (!x.finite()) fail(Status::NumericalFailure,"unbounded inverse");
    // A line projects affinely. Enclose the whole inverse directly,
    // including any clamped endpoints. Fall back on ambiguous slopes.
    auto const &s=p.segments[r.segment];
    if (!s.arc && s.degree==1) {
        auto q=divide(x-dot(s.controls[0],d),dot(s.first[0],d));
        if (q) {
            auto z=r.domain();
            return {std::clamp(q.value->lo,z.lo,z.hi),std::clamp(q.value->hi,z.lo,z.hi)};
        }
    }
    // A monotone projection has a clamped inverse. For any t in
    // the bracket, the mean value theorem encloses each inverse by
    // t + (x - projection(t))/slope. The same interval clamped to
    // the original domain covers queries beyond either end, by the
    // same inequality on the last chord to that end.
    auto domain=r.domain();
    if (domain.width()<.25 && domain.lo<domain.hi &&
        (!s.arc || (abs(s.arc->theta_b-s.arc->theta_a)*Interval(domain.width())).hi<2)) {
        auto v=first?*first:take(restrict_piece(p,{r.segment,domain.lo,domain.hi},w)).first;
        auto slope=dot(v,d);
        if (slope.finite() && !slope.contains(0)) {
            auto current=domain;
            for (int i=0;i<6;++i) {
                double t=std::midpoint(current.lo,current.hi);
                auto h=dot(take(evaluate(p,r.segment,t,w)),d);
                auto offset=divide(x-h,slope);
                if (!offset) break;
                auto y=Interval(t)+*offset.value;
                Interval next(std::clamp(y.lo,domain.lo,domain.hi),std::clamp(y.hi,domain.lo,domain.hi));
                next=intersection(current,next);
                if (!next.finite()) break;
                if (next.width()>=current.width()*.8 || next.lo==next.hi) return next;
                current=next;
            }
        }
    }
    auto bracket=[&](bool lower) {
        double l=r.from,h=r.to;
        for (unsigned i=0;i<64;++i) {
            double m=std::midpoint(l,h);
            if (m==l || m==h) break;
            auto v=dot(take(evaluate(p,r.segment,m,w)),d);
            if (!v.finite()) fail(Status::NumericalFailure,"projection inversion");
            if (lower?v.hi<x.lo:v.lo<=x.hi) l=m; else h=m;
        }
        return lower?l:h;
    };
    return hull(Interval(bracket(true)),Interval(bracket(false)));
}

Result<Relation> correspondence(Match const &m,Work &w)
{
    return checked([&] {
        auto kind=m.kind==Pairing::Projection?Form::Projected:Form::Linear;
        Traversal a{m.a.segment,m.a.a,m.a.b},b{m.b.segment,m.b.a,m.b.b};
        if (!(a.from<a.to && b.from<b.to)) fail(Status::InvalidInput,"empty matched range");
        return make({kind,a,m.reverse?flipped(b):b,m.tube,m.axis},w);
    });
}
Result<Relation> Detail::connector(Traversal a,Traversal b,double tube,Work &w)
{
    return checked([&] { return make({Form::Linear,a,b,tube},w); });
}
Result<Relation> concatenate(Relation const &x,Relation const &y,Work &w)
{
    return checked([&] {
        auto chain=[](Traversal a,Traversal b) {
            Traversal span{a.segment,a.from,b.to};
            if (a.to!=b.from || !fits(span,a) || !fits(span,b)) fail(Status::Unsupported,"nonmonotone join");
            return span;
        };
        if (!x || !y) fail(Status::InvalidInput,"missing map");
        return make({Form::Joined,chain(x->a,y->a),chain(x->b,y->b),std::max(x->tube,y->tube),{},x,y},w);
    });
}
Result<Relation> compose(Relation const &x,Relation const &y,Work &w)
{
    return checked([&] {
        if (!x || !y || x->b!=y->a) fail(Status::Unsupported,"unsynchronized composition");
        return make({Form::Composed,x->a,y->b,(Interval(x->tube)+Interval(y->tube)).hi,{},x,y},w);
    });
}
Result<Relation> Detail::clamped_map(Relation const &m,Traversal a,Traversal b,double tube,Work &w)
{
    return checked([&] {
        if (!m || !fits(m->a,a) || !fits(m->b,b) || !(tube>=m->tube))
            fail(Status::InvalidInput,"clamped restriction");
        return make({Form::Clamped,a,b,tube,{},m},w);
    });
}
Result<Relation> transpose_map(Relation const &x,Work &w)
{
    return checked([&] {
        if (!x) fail(Status::InvalidInput,"missing map");
        return make({Form::Transposed,x->b,x->a,x->tube,{},x},w);
    });
}
Result<Relation> reverse_map(Relation const &x,Work &w)
{
    return checked([&] {
        if (!x) fail(Status::InvalidInput,"missing map");
        return make({Form::Reversed,flipped(x->a),flipped(x->b),x->tube,{},x},w);
    });
}
Result<Relation> Detail::retain_brackets(Traversal a,Traversal b,double tube,GeneratorBlock const &v,Work &w)
{
    return checked([&] {
        auto n=v.knots.size();
        if (n>65) fail(Status::LimitExceeded,"split generator knot block");
        if (n<2 || !(a.from<a.to && b.from<b.to) ||
            !(0<=v.first_margin && v.first_margin<=tube && 0<=v.last_margin && v.last_margin<=tube))
            fail(Status::InvalidInput,"generator margins");
        auto ends=[&](Interval i,double u){return i.lo==u && i.hi==u;};
        if (!ends(v.knots.front().x,a.from) || !ends(v.knots.front().y,b.from) ||
            !ends(v.knots.back().x,a.to) || !ends(v.knots.back().y,b.to))
            fail(Status::InvalidInput,"generator endpoints");
        auto ordered=[](Interval l,Interval r){return l.lo<=r.lo && l.hi<=r.hi && r.finite();};
        for (size_t i=1;i<n;++i) {
            auto l=v.knots[i-1],r=v.knots[i];
            if (!ordered(l.x,r.x) || !ordered(l.y,r.y)) fail(Status::InvalidInput,"generator order");
        }
        take(w.reserve(n,sizeof(MapKnot)));
        take(w.reserve(1,sizeof(GeneratorBlock)+4*sizeof(void *)));
        Correspondence m{Form::Bracketed,a,b,tube};
        m.block=std::make_shared<GeneratorBlock const>(v);
        return make(std::move(m),w);
    });
}
Result<Relation> restrict_map(Pieces const &p,Relation const &x,Traversal a,Traversal b,Work &w)
{
    return checked([&] {
        if (!x || !fits(x->a,a) || !fits(x->b,b)) fail(Status::InvalidInput,"map restriction");
        if (!knot(p,x,a.from,b.from,w) || !knot(p,x,a.to,b.to,w))
            fail(Status::Unsupported,"unproved restriction endpoint");
        return make({Form::Restricted,a,b,x->tube,{},x},w);
    });
}
Result<Interval> mapped(Pieces const &p,Relation const &m,Interval x,bool inverse,Work &w)
{
    return checked([&] {
        if (!m || !x.finite()) fail(Status::InvalidInput,"map query");
        auto src=(inverse?m->b:m->a).domain();
        if (!src.contains(x.lo) || !src.contains(x.hi)) fail(Status::InvalidInput,"outside map");
        auto out=query(p,m,x,inverse,w);
        if (!out.finite()) fail(Status::NumericalFailure,"empty map image");
        return out;
    });
}
} // namespace Proof::GK
