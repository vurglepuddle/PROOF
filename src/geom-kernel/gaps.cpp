// SPDX-License-Identifier: GPL-2.0-or-later
#include "gaps.h"
#include "pair-detail.h"
#include "checked.h"
#include <algorithm>
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;
struct Inconclusive {};
void require(bool b) { if (!b) throw Inconclusive{}; }
int sign(Interval i) { return i.positive()?1:i.negative()?-1:0; }
double mid(Interval i) { return std::midpoint(i.lo,i.hi); }
template<class T> T attempt(Result<T> r)
{
    if (!r && (r.status==Status::Unsupported || r.status==Status::NumericalFailure)) throw Inconclusive{};
    return take(std::move(r));
}
Piece piece(Pieces const &p,Traversal r,Work &w)
{
    auto t=r.domain();
    return attempt(restrict_piece(p,{r.segment,t.lo,t.hi},w));
}
IPoint unit(Point axis)
{
    auto d=vector_box(axis);
    auto n=attempt(norm(d));
    return {attempt(divide(d.x,n)),attempt(divide(d.y,n))};
}
IPoint point(Pieces const &p,Traversal r,double t,Work &w) { return take(evaluate(p,r.segment,t,w)); }
std::optional<Traversal> sample(Pieces const &p,Traversal r,bool exit,bool &end,Work &w)
{
    bool forward=(r.from<r.to)==exit;
    double a=exit?r.to:r.from,b=forward?1:0;
    if (a==b) {
        auto const &s=p.segments[r.segment];
        auto next=forward?s.next:s.previous;
        if (!next) {
            end=forward?s.path_end:s.path_start;
            return {};
        }
        r.segment=*next;
        a=1-b;
    }
    auto q=point(p,r,a,w);
    auto const &s=p.segments[r.segment];
    // Try the tangent-speed estimate first. Only the certified chord
    // test can accept the sample. Keep the bisection for a poor hint.
    if (s.arc || s.degree>1) {
        IPoint v{};
        if (s.arc) {
            auto &e=*s.arc;
            auto sc=take(det_sincos(take(angle_at(e,a))));
            v=(e.v*sc.cos-e.u*sc.sin)*(e.theta_b-e.theta_a);
        } else {
            auto g=s.first;
            for (unsigned n=s.degree;n>1;--n) for (unsigned i=0;i<n-1;++i)
                g[i]=g[i]*Interval(1-a)+g[i+1]*Interval(a);
            v=g[0];
        }
        double speed=take(norm(v)).hi;
        if (speed>0) {
            double t=a+(forward?3:-3)*p.eps/speed;
            if (t>=0 && t<=1 && t!=a) {
                auto dist=take(norm(point(p,r,t,w)-q));
                if (dist.lo>=p.eps*2 && dist.hi<=p.eps*4)
                    return Traversal{r.segment,exit?a:t,exit?t:a};
            }
        }
    }
    double high=b;
    if (!s.arc && s.degree==1) {
        // Jump down the same bisection ladder on straight pieces. A lower
        // speed times the parameter span proves skipped samples exceed 4 eps.
        auto speed=take(norm(s.first[0])).lo;
        for (int i=0;i<52 && down(down(std::abs(b-a))*speed)>4*p.eps;++i) {
            high=b;
            b=std::midpoint(a,b);
        }
    }
    double low=a;
    for (unsigned i=0;i<64;++i) {
        double t=i?std::midpoint(low,high):b;
        auto dist=take(norm(point(p,r,t,w)-q));
        if (dist.lo>=p.eps*2 && dist.hi<=p.eps*4)
            return Traversal{r.segment,exit?a:t,exit?t:a};
        if (dist.lo>p.eps*2) high=t;
        else if (t==high || t==low) break;
        else low=t;
    }
    return {};
}

struct Graph {
    Pieces const &p;
    Traversal a,b;
    IPoint d;
    Work &w;
    Piece const &left,&right;
    // The domain and axis never change within one graph test.
    // Retain the last whole inverse bracket per side for repeated
    // slope/value/link queries at exactly the same abscissa.
    struct Entry { Interval key=Interval::empty(),parameter; std::optional<Piece> restricted; };
    mutable Entry cache[2]{};
    Entry &entry(Traversal r,Interval x) const {
        bool other=r.segment!=a.segment || r.from!=a.from || r.to!=a.to;
        auto &hit=cache[other];
        if (hit.key.lo!=x.lo || hit.key.hi!=x.hi) {
            hit.parameter=invert(p,r,d,x,w,other?&right.first:&left.first);
            hit.restricted.reset();
            hit.key=x;
        }
        return hit;
    }
    Interval x(Traversal r,double t) const { return dot(point(p,r,t,w),d); }
    Interval y(IPoint v) const { return cross(d,v); }
    Interval span() const {
        Interval range(std::max(x(a,a.from).hi,x(b,b.from).hi),std::min(x(a,a.to).lo,x(b,b.to).lo));
        require(range.finite() && range.lo<range.hi);
        return range;
    }
    Interval parameters(Traversal r,Interval x) const {
        return entry(r,x).parameter;
    }
    // Inversion yields a closed parameter bracket. Keep the whole bracket
    // for value and derivative bounds, never the nominal root alone.
    Piece at(Traversal r,Interval x) const {
        auto &hit=entry(r,x);
        auto t=hit.parameter;
        require(t.lo<t.hi);
        if (!hit.restricted) hit.restricted=attempt(restrict_piece(p,{r.segment,t.lo,t.hi},w));
        return *hit.restricted;
    }
    Interval difference(Interval x) const {
        auto u=at(a,x),v=at(b,x);
        return y(v.bounds.box-u.bounds.box);
    }
    Interval slope(Interval x) const {
        auto f=[&](Traversal r) {
            auto v=at(r,x).first;
            return attempt(divide(y(v),dot(d,v)));
        };
        return f(b)-f(a);
    }
    Interval second(Traversal r) const {
        auto v=piece(p,r,w);
        auto dx=dot(d,v.first);
        // Reversal changes both numerator and cubic denominator signs.
        require((r.from<r.to?dx:-dx).positive());
        return attempt(divide(v.curvature_numerator,square(dx)*dx));
    }
    GapLink link(Interval bracket,double ceiling) const {
        Interval x(mid(bracket));
        auto t=mid(parameters(a,x)),u=mid(parameters(b,x));
        double eta=take(norm(point(p,a,t,w)-point(p,b,u,w))).hi;
        require(eta<=ceiling);
        return {t,u,eta,bracket};
    }
};

GapLink isolate(Graph const &g,Interval r,int side,bool left)
{
    double eps=g.p.eps;
    for (unsigned i=0;i<64 && r.width()>eps/16;++i) {
        take(g.w.charge(Cost::Root));
        double m=mid(r);
        bool improved=false;
        for (double x:{m,std::midpoint(r.lo,m),std::midpoint(m,r.hi)}) {
            int s=sign(g.difference(Interval(x)))*side;
            if (!s || x==r.lo || x==r.hi) continue;
            if ((s>0)==left) r.lo=x; else r.hi=x;
            improved=true;
            break;
        }
        require(improved);
    }
    require(r.width()<=eps/16 && sign(g.slope(r))*side==(left?-1:1));
    return g.link(r,eps/16);
}

Gap classify(Pieces const &p,Correspondence const &m,Fork const &l,Fork const &r,Work &w)
{
    require(l.side && r.side);
    auto line=[&](Traversal r) { auto &s=p.segments[r.segment]; return !s.arc && s.degree==1; };
    require(!line(m.a) || !line(m.b)); // identically zero second derivative
    require(l.a.segment==m.a.segment && r.a.segment==m.a.segment &&
            l.b.segment==m.b.segment && r.b.segment==m.b.segment);
    Traversal a{m.a.segment,l.a.from,r.a.to},b{m.b.segment,l.b.from,r.b.to};
    auto u=piece(p,a,w),v=piece(p,b,w);
    auto axis=common_axis(u,v,b.from>b.to,Projection::HalfLength);
    require(axis && a.from<a.to);
    Graph g{p,a,b,unit(*axis),w,u,v};
    auto X=g.span();
    for (auto range:{m.a,m.b}) {
        require(g.x(range,range.from).lo>=X.lo && g.x(range,range.to).hi<=X.hi);
    }
    int s=l.side;
    if (l.side!=r.side) {
        // A shallow crossing can occupy many overlapping locator boxes.
        // Prove one root on their hull, including both probe tails.
        require(sign(g.difference(Interval(X.lo)))==s && sign(g.difference(Interval(X.hi)))==-s);
        auto slope=[&](Piece const &q) {
            return attempt(divide(g.y(q.first),dot(g.d,q.first)));
        };
        require(sign(slope(v)-slope(u))==-s);
        Gap out;
        out.axis=*axis;
        out.side=-s;
        out.domain=X;
        out.links[0]=isolate(g,X,-s,false);
        out.decision=Gap::Decision::OneRoot;
        return out;
    }
    require(sign(g.difference(Interval(X.lo)))==s && sign(g.difference(Interval(X.hi)))==s);
    auto curvature=(g.second(b)-g.second(a))*Interval(s);
    require(curvature.positive() && curvature.finite());
    auto search=X;
    double x=mid(search);
    for (unsigned i=0;i<48;++i) {
        take(w.charge(Cost::Root));
        auto derivative=g.slope(Interval(x));
        if ((abs(derivative)*Interval(X.width())).hi<=p.eps/128) break;
        int slope=sign(derivative)*s;
        if (slope==0 || x==search.lo || x==search.hi) break;
        (slope<0?search.lo:search.hi)=x;
        // Newton suggests a minimum only. Keep the certified sign
        // bracket and fall back to bisection. The tangent inequality
        // below charges the actual residual slope on the entire span.
        double next=x-s*mid(derivative)/mid(curvature);
        x=i<5 && next>search.lo && next<search.hi?next:mid(search);
    }
    require(x>X.lo && x<X.hi);
    auto G=g.difference(Interval(x))*Interval(s),H=abs(g.slope(Interval(x)));
    Interval minimum((G-H*Interval(X.width())).lo,G.hi);
    require(minimum.finite());
    Gap out;
    out.axis=*axis; out.side=s; out.domain=X; out.minimum=minimum; out.curvature_lower=curvature.lo;
    if (minimum.lo>p.eps/4) out.decision=Gap::Decision::Distinct;
    else if (minimum.hi<-p.eps/4) {
        out.links[0]=isolate(g,{X.lo,x},s,true);
        out.links[1]=isolate(g,{x,X.hi},s,false);
        out.decision=Gap::Decision::TwoRoots;
    } else if (minimum.lo>=-p.eps/2 && minimum.hi<=p.eps/2) {
        // The minimum enclosure above decides the contact. For arcs,
        // refine the placement as well. A small vertical residual alone
        // can leave the source tangents on opposite sides of the minimum.
        // Stay inside the same common domain and recheck the actual link.
        if (p.segments[a.segment].arc && p.segments[b.segment].arc) {
            for (unsigned j=0;j<3;++j) {
                take(w.charge(Cost::Root));
                auto h=g.slope(Interval(x));
                if (abs(h).hi<0x1p-46) break;
                double next=x-s*mid(h)/mid(curvature);
                if (next==x || !(X.lo<next && next<X.hi)) break;
                x=next;
            }
        }
        out.links[0]=g.link(Interval(x),p.eps/2);
        out.decision=Gap::Decision::Touch;
    }
    return out;
}
}

Result<Fork> probe_fork(Pieces const &p,Correspondence const &m,bool exit,Work &w)
{
    return checked([&] {
        take(w.poll());
        try {
            bool ea=false,eb=false;
            auto a=sample(p,m.a,exit,ea,w),b=sample(p,m.b,exit,eb,w);
            Fork f;
            f.path_end=ea || eb;
            if (!a || !b) return f;
            auto u=piece(p,*a,w),v=piece(p,*b,w);
            auto d=common_axis(u,v,b->from>b->to,Projection::HalfLength);
            require(d && a->from<a->to);
            Graph g{p,*a,*b,unit(*d),w,u,v};
            f.a=*a; f.b=*b; f.axis=*d; f.x=mid(g.span());
            f.difference=g.difference(Interval(f.x));
            f.side=sign(f.difference);
            return f;
        } catch (Inconclusive const &) { return Fork{}; }
    });
}

Result<Gap> convex_gap(Pieces const &p,Correspondence const &m,Fork const &l,Fork const &r,Work &w)
{
    return checked([&] {
        take(w.poll());
        try { return classify(p,m,l,r,w); }
        catch (Inconclusive const &) { return Gap{}; }
    });
}
} // namespace Proof::GK
