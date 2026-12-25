// SPDX-License-Identifier: GPL-2.0-or-later
#include "dd.h"
#include "stretches.h"
#include "checked.h"
#include "pair-detail.h"
#include <algorithm>
#include <numeric>
#include <tuple>

namespace Proof::GK {
namespace {
using namespace Detail;
auto key(Range r) { return std::tuple{r.segment,r.a,r.b}; }
auto sort_key(Terminal const &t)
{
    auto const &m=std::get<Match>(t.witness);
    return std::tuple{m.a.segment,m.b.segment,m.reverse,m.a.a,m.a.b,
                      m.reverse?-m.b.b:m.b.a,m.b.a,m.b.b};
}
double radius(Pieces const &p,Traversal r,Work &w)
{
    if (r.from==r.to) return 0;
    auto i=r.domain();
    auto h=take(restrict_piece(p,{r.segment,i.lo,i.hi},w)).bounds;
    if (r.from<r.to) return h.radius;
    std::reverse(h.controls.begin(),h.controls.begin()+h.count);
    return take(bound_controls(h.points())).radius;
}
double length(Pieces const &p,Traversal r,Work &w)
{
    if (r.from==r.to) return 0;
    auto i=r.domain();
    if (auto const &e=p.segments[r.segment].arc) {
        // A chain can cross quadrant hints and exceed the short-arc domain.
        auto speed=(take(norm(e->u))+take(norm(e->v)))*abs(e->theta_b-e->theta_a);
        return (speed*Interval(i.width())).hi;
    }
    auto v=take(restrict_piece(p,{r.segment,i.lo,i.hi},w));
    return (take(norm(v.first))*Interval(i.width())).hi;
}

Relation balanced(std::vector<Relation> const &parts,size_t lo,size_t hi,Work &w)
{
    if (hi-lo==1) return parts[lo];
    auto m=std::midpoint(lo,hi);
    auto a=balanced(parts,lo,m,w);
    auto b=balanced(parts,m,hi,w);
    return take(concatenate(a,b,w));
}

void classify(Pieces const &p,Stretch &s,Work &w)
{
    auto const &m=*s.map;
    s.entry=take(probe_fork(p,m,false,w));
    s.exit=take(probe_fork(p,m,true,w));
    auto &l=s.entry,&r=s.exit;
    s.needs_disk=s.ambiguous || (!l.path_end && !l.side) || (!r.path_end && !r.side);
    if (length(p,m.a,w)<=p.eps/2 && length(p,m.b,w)<=p.eps/2) {
        s.short_pair=true;
        s.contact=(!l.side || !r.side)?Contact::End:l.side==r.side?Contact::Touch:Contact::Crossing;
        return;
    }
    if (!s.ambiguous && l.side && l.side==r.side) {
        s.gap=take(convex_gap(p,m,l,r,w));
        switch (s.gap.decision) {
            case Gap::Decision::Touch: s.contact=Contact::Touch; break;
            case Gap::Decision::Distinct: s.contact=Contact::Distinct; break;
            case Gap::Decision::TwoRoots: s.contact=Contact::TwoRoots; break;
            default: break;
        }
    }
}
}

namespace {
// Special case of the ordered graph proof for an interior, shallow
// line crossing. Keep the complete Near tiling (no Cross exit and
// no change to kappa). Unlike arbitrary curves the difference of
// two straight graphs is affine. A strictly signed determinant and
// one enclosed interior zero prove the only root and both orders on
// their common domain. Revoke to the original bands on failed replay.
bool straight_root(Pieces const &p,Traversal a,Traversal b,Gap &g,Work &w)
{
    auto &s=p.segments[a.segment],&t=p.segments[b.segment];
    if (s.arc || t.arc || s.degree!=1 || t.degree!=1) return false;
    auto l=s.controls[0],r=s.controls[1],u=t.controls[0],v=t.controls[1];
    bool reverse=b.to<b.from;
    if (reverse) std::swap(u,v);
    auto x=r-l,y=v-u;
    auto det=cross(x,y);
    if (!det.finite() || det.contains(0)) return false;
    auto ta=divide(cross(u-l,y),det),tb=divide(cross(u-l,x),det);
    if (!ta || !tb) return false;
    auto ta0=*ta.value,tb0=reverse?Interval(1)-*tb.value:*tb.value;
    if (!(a.from<ta0.lo && ta0.hi<a.to && b.domain().lo<tb0.lo && tb0.hi<b.domain().hi))
        return false;
    // An axis-aligned projection has exact unit length. Demand
    // coverage *beyond* both matched ranges from both segments.
    for (int i=0;i<2;++i) {
        Point d{i?0.:1.,i?1.:0.};
        if (dot(x,vector_box(d)).negative()) d=-d;
        auto axis=vector_box(d);
        if (!dot(x,axis).positive() || !dot(y,axis).positive()) continue;
        auto lo=std::max(dot(l,axis).hi,dot(u,axis).hi);
        auto hi=std::min(dot(r,axis).lo,dot(v,axis).lo);
        Interval span=Interval::empty();
        for (auto &m:{a,b}) for (auto z:{m.from,m.to})
            span=hull(span,dot(take(evaluate(p,m.segment,z,w)),axis));
        if (!(lo<span.lo && span.hi<hi)) continue;
        double m=std::midpoint(ta0.lo,ta0.hi),n=std::midpoint(tb0.lo,tb0.hi);
        auto q=take(evaluate(p,a.segment,m,w)),z=take(evaluate(p,b.segment,n,w));
        auto residual=take(norm(q-z)).hi;
        auto root=dot(l+x*ta0,axis);
        if (!(root.lo>span.lo && root.hi<span.hi && root.width()<=p.eps/16 && residual<=p.eps/16 &&
              (take(norm(x))*Interval(ta0.width())).hi<=p.eps/16 &&
              (take(norm(y))*Interval(tb0.width())).hi<=p.eps/16)) continue;
        g.decision=Gap::Decision::OneRoot;
        g.axis=d;
        g.domain=Interval(std::midpoint(lo,span.lo),std::midpoint(hi,span.hi));
        g.side=det.positive()?1:-1;
        g.links[0]={m,n,residual,root};
        return true;
    }
    return false;
}

// The same point of the page, exactly: equal numbers under one affine, or equal sums
// of a coordinate and a shift. Equal rounded results alone could conceal a real crossing.
bool same_anchor(InputSet const &in,Segment const &u,bool u_end,Segment const &v,bool v_end)
{
    auto anchor=[&](Segment const &z,bool last) {
        auto &path=in.operands[z.source.operand].paths[z.source.path];
        size_t t=z.source.segment+last;
        return !t || t>path.commands.size()?path.start:path.commands[t-1].end;
    };
    auto &ma=in.operands[u.source.operand].to_kernel;
    auto &mb=in.operands[v.source.operand].to_kernel;
    auto aa=anchor(u,u_end),ab=anchor(v,v_end);
    if (aa==ab && ma==mb) return true;
    // Two instances of the same shape often have different local anchors.
    for (auto &m:{ma,mb})
        if (m[0]!=1 || m[1]!=0 || m[2]!=0 || m[3]!=1) return false;
    for (unsigned k:{0,1}) {
        auto lhs=two_sum(aa[k],ma[k+4]),rhs=two_sum(ab[k],mb[k+4]);
        if (!lhs || !rhs || lhs.value->hi!=rhs.value->hi || lhs.value->lo!=rhs.value->lo) return false;
    }
    return true;
}

// Exact incidence on the interior of a straight segment. The common
// affine preserves it. The double parameter is a hint, checked by the
// same residual test as an endpoint. Zero determinant by equality of
// the two exact products of exactly represented differences.
bool on_line(InputSet const &in,Segment const &s,Segment const &t,bool last,double &parameter)
{
    if (s.arc || (s.degree!=1 && s.degree!=3) || in.operands[s.source.operand].to_kernel!=in.operands[t.source.operand].to_kernel)
        return false;
    auto at=[&](Segment const &z,bool end) {
        auto &path=in.operands[z.source.operand].paths[z.source.path];
        size_t n=z.source.segment+end;
        return !n || n>path.commands.size()?path.start:path.commands[n-1].end;
    };
    auto a=at(s,false),b=at(s,true),q=at(t,last);
    if (s.degree==3) {
        auto &c=in.operands[s.source.operand].paths[s.source.path].commands[s.source.segment];
        auto h=std::get_if<std::array<Point,2>>(&c.controls);
        if (!h || (*h)[0]!=a || (*h)[1]!=b) return false;
    }
    for (auto v:{b,q}) for (int i:{0,1}) {
        auto d=two_sum(v[i],-a[i]);
        if (!d || d.value->lo!=0) return false;
    }
    auto d=b-a,h=q-a;
    auto x=two_product(d[0],h[1]),y=two_product(d[1],h[0]);
    if (!x || !y || x.value->hi!=y.value->hi || x.value->lo!=y.value->lo) return false;
    unsigned i=std::abs(d[0])>=std::abs(d[1])?0:1;
    if (d[i]==0) return false;
    parameter=h[i]/d[i];
    if (!(parameter>0 && parameter<1)) return false;
    if (s.degree==3 && parameter!=.5) {
        // The same oriented line, with both handles pulled in.
        double lo=0,hi=1;
        for (int k=0;k<56;++k) {
            double m=std::midpoint(lo,hi);
            (m*m*(3-2*m)<parameter?lo:hi)=m;
        }
        parameter=std::midpoint(lo,hi);
    }
    return parameter>0 && parameter<1;
}

// Two ends going in opposite directions. The matched tail is an
// artefact of the locator, not an interval to weld. Along this axis
// both lengths added together cost at most twice the separation.
bool opposed(InputSet const &in,Pieces const &p,Traversal a,Traversal b,Work &w)
{
    bool end=a.from!=0;
    double t=end?b.from:b.to;
    if ((end && a.to!=1) || (t!=0 && t!=1) || a.segment==b.segment ||
        !same_anchor(in,p.segments[a.segment],end,p.segments[b.segment],t!=0)) return false;
    auto x=restrict_piece(p,{a.segment,a.from,a.to},w);
    auto y=restrict_piece(p,{b.segment,b.domain().lo,b.domain().hi},w);
    if (!x || !y) {
        for (auto z:{&x,&y}) if (!*z && z->status!=Status::Unsupported && z->status!=Status::NumericalFailure)
            throw Failure{z->status,z->detail};
        return false;
    }
    auto axis=find_axis(x.value->directions,Projection::HalfLength);
    return axis && projects(y.value->directions,b.from>b.to?-*axis:*axis,Projection::HalfLength);
}

// Edges that meet in a common end at a small angle, as slices of a pie do, or that leave it
// together, as a side and the round corner that follows it. Bands of several such edges pull cuts
// too far apart into one class, are wider than a bundle may be, or never close. But if every
// tangent of B turns the same way from every tangent of A, the difference g of the two graphs, zero
// at the common point, changes strictly in one direction (the first two tangents may be parallel).
// Or let X be the distance from there: with |g'(0)| <= H and g'' >= m > 0, g >= m X^2/2 - H X, so
// g is positive beyond 2H/m, and that is no farther than a contact may be moved. Either way they
// have a fixed order beyond that zone. A second root inside it is unresolved. Replayed on the emitted
// map, like the other proofs.
bool fan(InputSet const &in,Pieces const &p,Fork const &far,Traversal a,Traversal b,bool end,Gap &g,Work &w)
{
    double x=end?a.to:a.from,y=end?b.to:b.from;
    bool back=b.from>b.to;
    if (a.segment==b.segment) return false;
    if (!far.side || far.a.segment!=a.segment || far.b.segment!=b.segment) return false;
    auto &A=p.segments[a.segment],&B=p.segments[b.segment];
    bool anchored=x==double(end);
    if (anchored && y==double(end!=back)) {
        if (!same_anchor(in,A,end,B,y!=0)) return false;
    } else if (x==double(end)) {
        if (!on_line(in,B,A,end,y)) return false;
        y=std::clamp(y,b.domain().lo,b.domain().hi);
    } else if (y==double(end!=back)) {
        if (!on_line(in,A,B,y!=0,x)) return false;
        x=std::clamp(x,a.domain().lo,a.domain().hi);
    } else return false;
    auto restricted=[&](Traversal r,Traversal probe)->std::optional<Piece> {
        auto t=hull(r.domain(),probe.domain());
        auto z=restrict_piece(p,{r.segment,t.lo,t.hi},w);
        if (z) return std::move(*z.value);
        if (z.status!=Status::Unsupported && z.status!=Status::NumericalFailure) throw Failure{z.status,z.detail};
        return {};
    };
    auto m=restricted(a,far.a),n=restricted(b,far.b);
    if (!m || !n || m->point || n->point) return false;
    if (!projects(m->directions,far.axis,Projection::HalfLength) ||
        !projects(n->directions,back?-far.axis:far.axis,Projection::HalfLength)) return false;
    auto length=take(norm(vector_box(far.axis)));
    if (!length.positive()) return false;
    IPoint d{take(divide(Interval(far.axis[0]),length)),take(divide(Interval(far.axis[1]),length))};
    int side=end?-far.side:far.side;
    auto &u=m->directions,&v=n->directions;
    unsigned first=end?u.count-1:0,second=(y!=0)?v.count-1:0;
    bool strict=true,turned=false;
    for (unsigned i=0;i<u.count;++i) for (unsigned j=0;j<v.count;++j) {
        auto det=cross(u.generators[i],v.generators[j])*Interval(back?-side:side);
        turned|=det.positive();
        strict&=det.positive() || (i==first && j==second && det.lo==0 && det.hi==0);
    }
    double zone=0;
    if (!strict || !turned) {
        // Two arcs that go on together on the other side as well are one touch, see seam().
        if (p.segments[a.segment].arc && p.segments[b.segment].arc) return false;
        auto f=u.generators[first],h=v.generators[second];
        auto line=[](Segment const &s) { return s.line_image(); };
        auto dx=dot(d,line(A)?f:m->first),dy=dot(d,line(B)?h:n->first),divisor=dot(d,f)*dot(d,h);
        if (dx.contains(0) || dy.contains(0) || divisor.contains(0)) return false;
        auto bend=[](Piece const &q,Interval speed) { return divide(q.curvature_numerator,speed*square(speed)); };
        auto zero=Result<Interval>::success(Interval(0));
        auto ka=line(A)?zero:bend(*m,dx),kb=line(B)?zero:bend(*n,dy),slope=divide(cross(f,h),divisor);
        if (!ka || !kb || !slope) return false;
        auto more=(*kb.value-*ka.value)*Interval(far.side);
        if (!more.positive()) return false;
        // The slope away from the common point, positive on the far side.
        auto away=*slope.value*Interval(end?-far.side:far.side);
        if (away.lo<0) {
            auto blur=divide(Interval(-away.lo)*Interval(2),Interval(more.lo));
            if (!blur || !(blur.value->hi<=p.eps/16)) return false;
            zone=blur.value->hi;
        }
        g.curvature_lower=more.lo;
    }
    auto l=take(evaluate(p,a.segment,x,w)),r=take(evaluate(p,b.segment,y,w));
    auto eta=take(norm(l-r)).hi;
    if (eta>p.eps/16) return false;
    auto at=dot(anchored?l:r,d);
    // Measured outwards from the common point.
    auto out=[&](Interval v) { return end?at-v:v-at; };
    auto reach=min(out(dot(endpoint(*m,!end),d)),out(dot(endpoint(*n,!end==!back),d)));
    auto matched=Interval(0);
    for (auto q:{a,b}) matched=max(matched,out(dot(take(evaluate(p,q.segment,end?q.from:q.to,w)),d)));
    if (!(matched.hi<reach.lo)) return false;
    double stop=std::midpoint(std::max(matched.hi,zone),reach.lo);
    auto limit=end?(at-Interval(stop)).hi:(at+Interval(stop)).lo;
    auto extent=out(Interval(limit));
    if (!(extent.lo>std::max(matched.hi,zone) && extent.hi<reach.lo)) return false;
    g.decision=Gap::Decision::Fan;
    g.at_end=end;
    g.axis=far.axis;
    g.side=side;
    // Slopes in these cones are <2 in magnitude. The negative
    // excursion is at most H^2/(2m) = H*zone/4 <= zone.
    g.minimum=Interval(-zone,0);
    // The common vertex may move a little. Nothing else is looked at on that side.
    g.domain=end?Interval(limit,(at+Interval(p.eps*2)).hi):Interval((at-Interval(p.eps*2)).lo,limit);
    g.links[0]={x,y,eta,at};
    return true;
}

// A shared bitwise anchor under the same affine gives g=0 exactly.
// Test each one-sided derivative independently. Nearly circular arcs
// need not be exact quarters after translation in binary64.
void seam(InputSet const &in,Pieces const &p,Stretch &s,Traversal a,Traversal b,bool end,Work &w)
{
    double x=end?a.to:a.from,y=end?b.to:b.from;
    if (x!=double(end) || (y!=0 && y!=1)) return;
    auto &u=p.segments[a.segment],&v=p.segments[b.segment];
    auto i=end?u.next:u.previous,j=y?v.next:v.previous;
    if (!i || !j) return;
    if (!u.arc || !v.arc || !p.segments[*i].arc || !p.segments[*j].arc) return;
    if (!same_anchor(in,u,end,v,y!=0)) return;
    auto &far=end?s.entry:s.exit;
    if (!far.side || far.a.segment!=a.segment || far.b.segment!=b.segment) return;
    auto axis=far.axis;
    auto length=take(norm(vector_box(axis)));
    if (!length.positive()) return;
    IPoint d{take(divide(Interval(axis[0]),length)),take(divide(Interval(axis[1]),length))};
    // Two convex halves. With X measured outwards from the join,
    // g(X) >= m X^2/2 - H X. Check both outer signs and the minimum
    // (-H^2/(2m)) on each half, even if g' jumps at the join.
    auto outer=[&](Traversal r,Traversal probe) {
        auto t=hull(r.domain(),probe.domain());
        return Range{r.segment,t.lo,t.hi};
    };
    auto across=[](size_t seg,bool last){return Range{seg,last?.875:0,last?1:.125};};
    Gap g;
    g.minimum=Interval(0);
    double slope=0;
    g.side=far.side; g.axis=axis;
    g.curvature_lower=std::numeric_limits<double>::infinity();
    Interval lo,hi;
    for (bool other:{false,true}) {
        auto l=other?across(*i,!end):outer(a,far.a);
        auto r=other?across(*j,!y):outer(b,far.b);
        auto m=take(restrict_piece(p,l,w)),n=take(restrict_piece(p,r,w));
        IPoint f=m.first,h=n.first;
        auto dx=dot(d,f),dy=dot(d,h);
        if (!projects(m.directions,axis,Projection::HalfLength) ||
            !projects(n.directions,b.from<b.to?axis:-axis,Projection::HalfLength)) return;
        if (!dx.positive() || !(b.from<b.to?dy:-dy).positive()) return;
        auto second=[](Piece const &q,Interval speed) {
            return take(divide(q.curvature_numerator,speed*square(speed)));
        };
        auto diff=(second(n,dy)-second(m,dx))*Interval(g.side);
        if (!diff.positive()) return;
        g.curvature_lower=std::min(g.curvature_lower,diff.lo);
        bool last=end==other;
        auto derivative=[&](size_t id,bool at_end) {
            auto &e=*p.segments[id].arc;
            auto sc=take(det_sincos(at_end?e.theta_b:e.theta_a));
            return e.v*sc.cos-e.u*sc.sin;
        };
        auto fa=derivative(l.segment,!last),fb=derivative(r.segment,last!=(b.from<b.to));
        auto divisor=dot(d,fa)*dot(d,fb);
        if (divisor.contains(0)) return;
        auto outward=take(divide(cross(fa,fb),divisor))*Interval(last?g.side:-g.side);
        if (outward.negative()) return; // a proved second crossing on this half
        slope=std::max(slope,abs(outward).hi);
        auto pa=dot(endpoint(m,last),d),pb=dot(endpoint(n,last==(b.from<b.to)),d);
        if (last) hi=min(pa,pb);
        else lo=max(pa,pb);
    }
    auto l=take(evaluate(p,a.segment,x,w)),r=take(evaluate(p,b.segment,y,w));
    auto eta=take(norm(l-r)).hi;
    if (eta>p.eps/2) return;
    auto at=dot(l,d);
    if (!(lo.hi<at.lo && at.hi<hi.lo)) return;
    auto m=Interval(g.curvature_lower);
    auto H=Interval(slope);
    for (auto distance:{at-lo,hi-at}) if ((m*distance).lo<=(H*Interval(2)).hi) return;
    g.minimum=Interval(-take(divide(square(H),m*Interval(2))).hi,0);
    if (g.minimum.lo < -p.eps/4) return;
    for (auto q:{a,b}) {
        auto outer_x=dot(take(evaluate(p,q.segment,end?q.from:q.to,w)),d);
        if (outer_x.lo<lo.hi || outer_x.hi>hi.lo) return;
    }
    g.domain=Interval(lo.hi,hi.lo);
    g.links[0]={x,y,eta,dot(l,d)};
    g.decision=Gap::Decision::Touch;
    s.gap=g;
    s.contact=Contact::Touch;
}
}

Result<bool> source_seams(InputSet const &in,Pieces const &p,Contacts &c,Work &w)
{
    return checked([&] {
        // Some cover leaves overlap in parameter. Keep their separate
        // correspondences (in particular for revocation). We may prove
        // order on a larger common graph domain, never infer a new tube.
        auto &v=c.stretches;
        for (size_t i=0,j;i<v.size();i=j) {
            poll(w);
            auto a=v[i].map->a,b=v[i].map->b;
            bool back=b.from>b.to;
            bool ok=true,long_band=false;
            for (j=i;j<v.size();++j) {
                poll(w);
                auto &s=v[j];
                auto x=s.map->a,y=s.map->b;
                if (x.segment!=a.segment || y.segment!=b.segment || (y.from>y.to)!=back) break;
                long_band |= !s.short_pair;
                ok &= !s.ambiguous && s.contact!=Contact::TwoRoots && s.contact!=Contact::Crossing;
                a.from=std::min(x.from,a.from); a.to=std::max(x.to,a.to);
                b.from=back?std::max(y.from,b.from):std::min(y.from,b.from);
                b.to=back?std::min(y.to,b.to):std::max(y.to,b.to);
            }
            Gap linear;
            if (long_band && straight_root(p,a,b,linear,w)) {
                for (size_t h=i;h<j;++h) {
                    v[h].contact=Contact::Crossing;
                    v[h].gap=linear;
                }
                continue;
            }
            // The ranges near a common end, each connected run by itself.
            bool fanned=false;
            for (size_t h=i,k;h<j;h=k) {
                auto &s=v[h];
                auto x=s.map->a,y=s.map->b;
                bool usable=!s.ambiguous && s.gap.decision!=Gap::Decision::TwoRoots;
                for (k=h+1;k<j && v[k].map->a.from<=x.to;++k) {
                    poll(w);
                    auto &q=*v[k].map;
                    usable &= !v[k].ambiguous && v[k].gap.decision!=Gap::Decision::TwoRoots;
                    x.to=std::max(q.a.to,x.to);
                    y.from=back?std::max(q.b.from,y.from):std::min(q.b.from,y.from);
                    y.to=back?std::min(q.b.to,y.to):std::max(q.b.to,y.to);
                }
                if (!usable) continue;
                if (s.gap.decision==Gap::Decision::Bundle && opposed(in,p,x,y,w)) {
                    bool end=x.from!=0;
                    for (size_t z=h;z<k;++z) {
                        v[z].gap={};
                        v[z].opposed=true;
                        v[z].gap.links[0]={double(end),end?y.from:y.to,0,{}};
                    }
                    continue;
                }
                Correspondence domain{};
                domain.a=x; domain.b=y;
                if (x.from>0 && x.to<1 && y.domain().lo>0 && y.domain().hi<1) {
                    if (k==h+1 && s.short_pair) continue;
                    auto l=k==h+1?s.entry:take(probe_fork(p,domain,false,w));
                    auto r=k==h+1?s.exit:take(probe_fork(p,domain,true,w));
                    if (l.side && r.side && (l.side!=r.side || k>h+1)) {
                        auto order=take(convex_gap(p,domain,l,r,w));
                        if (order.decision!=Gap::Decision::Bundle) {
                            Contact kind=order.decision==Gap::Decision::OneRoot?Contact::Crossing:
                                order.decision==Gap::Decision::Touch?Contact::Touch:
                                order.decision==Gap::Decision::TwoRoots?Contact::TwoRoots:Contact::Distinct;
                            for (size_t z=h;z<k;++z) { v[z].contact=kind; v[z].gap=order; }
                            fanned=true;
                        }
                    }
                    continue;
                }
                for (bool end:{false,true}) {
                    if ((end?x.to:x.from)!=double(end) && (end?y.to:y.from)!=double(back!=end)) continue;
                    Gap g;
                    auto far=k==h+1?(end?s.entry:s.exit):take(probe_fork(p,domain,!end,w));
                    if (!fan(in,p,far,x,y,end,g,w)) continue;
                    for (size_t z=h;z<k;++z) { v[z].contact=Contact::End; v[z].gap=g; }
                    fanned=true;
                    break;
                }
            }
            if (fanned) continue;
            if (!ok || !long_band || !p.segments[a.segment].arc || !p.segments[b.segment].arc) continue;
            Stretch proof=v[i];
            if (j!=i+1) {
                Correspondence domain{};
                domain.a=a; domain.b=b;
                proof.entry=take(probe_fork(p,domain,false,w));
                proof.exit=take(probe_fork(p,domain,true,w));
                proof.gap={};
                if (proof.entry.side && proof.entry.side==proof.exit.side)
                    proof.gap=take(convex_gap(p,domain,proof.entry,proof.exit,w));
            } else if (proof.contact!=Contact::Bundle) continue;
            if (!proof.entry.side && proof.exit.side) seam(in,p,proof,a,b,false,w);
            else if (proof.entry.side && !proof.exit.side) seam(in,p,proof,a,b,true,w);
            if (proof.gap.decision!=Gap::Decision::Touch) continue;
            for (size_t h=i;h<j;++h) {
                v[h].contact=Contact::Touch;
                v[h].gap=proof.gap;
            }
        }
        return true;
    });
}

// Overlapping matches can impose several incompatible parameter
// pairings near a shallow crossing. Replace a whole connected run
// only after re-proving the locator on EVERY inherited product.
// A common half-length cone covers both full parameter hulls. The
// new matched ranges contain all old ones. For each old box at
// least one start and one end are still covered (or exceeded).
// Thus t,u in that box cannot both precede or both follow the new
// match. If either is inside, use its new partner. If on opposite
// tails use the intervening end. Projection costs at most eps/2
// plus the new tube, hence <= 3 eps in length, just as in §2.2.
// Keep the leaf indices for replay. No weld follows from this proof.
Result<bool> regroup(Pieces const &p,Cover const &cover,Contacts &c,Work &w)
{
    return checked([&] {
        auto &v=c.stretches;
        auto group=[&](size_t first,size_t end)->std::optional<Stretch> {
            auto begin=v[first].begin,stop=v[end-1].end;
            auto &t=cover.leaves[c.near[begin]];
            auto m=std::get<Match>(t.witness);
            auto box=t.box;
            auto grow=[](Range &a,Range b) {
                a.a=std::min(a.a,b.a); a.b=std::max(a.b,b.b);
            };
            for (size_t j=begin;j<stop;++j) {
                step<Cost::Candidate>(w);
                auto &l=cover.leaves[c.near[j]];
                auto &z=std::get<Match>(l.witness);
                if (z.reverse!=m.reverse || z.ambiguous || m.a.segment!=z.a.segment ||
                    m.b.segment!=z.b.segment)
                    return {};
                grow(m.a,z.a); grow(m.b,z.b);
                grow(box.first,l.box.first); grow(box.second,l.box.second);
            }
            auto match=spanning_match(p,box.first,box.second,m.a,m.b,m.reverse,w);
            if (!match) return {};
            Stretch s{};
            s.begin=begin; s.end=stop;
            s.map=take(correspondence(*match,w));
            classify(p,s,w);
            return s;
        };
        size_t n=0;
        for (size_t i=0,j;i<v.size();i=j) {
            poll(w);
            auto &s=v[i];
            auto a=s.map->a,b=s.map->b;
            bool reverse=b.to<b.from;
            auto x=a.domain();
            auto gap=[&](Interval h,Traversal q) {
                auto r=q.domain();
                auto distance=[&](double l,double r) {
                    return take(norm(take(evaluate(p,q.segment,l,w))-take(evaluate(p,q.segment,r,w)))).lo;
                };
                if (r.lo>h.hi) return distance(h.hi,r.lo);
                if (r.hi<h.lo) return distance(r.hi,h.lo);
                return 0.;
            };
            j=i+1;
            if (a.segment!=b.segment && s.gap.decision==Gap::Decision::Bundle && !s.ambiguous)
                for (;j<v.size();++j) {
                    poll(w);
                    auto &q=v[j];
                    auto &m=*q.map;
                    if (q.gap.decision!=Gap::Decision::Bundle || q.ambiguous ||
                        m.a.segment!=a.segment || m.b.segment!=b.segment ||
                        (m.b.to<m.b.from)!=reverse) break;
                    if (gap(x,m.a)>p.eps/8) break;
                    x=hull(x,m.a.domain());
                }
            if (j>i+1) if (auto r=group(i,j)) {
                v[n++]=std::move(*r);
                continue;
            }
            for (size_t h=i;h<j;++h,++n) if (n!=h) v[n]=std::move(v[h]);
        }
        bool changed=n!=v.size();
        v.resize(n);
        return changed;
    });
}

Result<Contacts> contacts(Pieces const &p,Cover const &c,Work &w)
{
    return checked([&] {
        take(w.poll());
        Contacts out;
        auto const &v=c.leaves;
        size_t counts[4]={};
        for (auto const &r:v) { poll(w); ++counts[r.witness.index()]; }
        take(w.reserve(counts[1]+counts[2]+counts[3],sizeof(size_t)));
        out.joint.reserve(counts[1]);
        out.cross.reserve(counts[2]);
        out.near.reserve(counts[3]);
        for (size_t i=0;i<v.size();++i) {
            poll(w);
            if (std::holds_alternative<Joint>(v[i].witness)) append(out.joint,i,w);
            if (std::holds_alternative<Cross>(v[i].witness)) append(out.cross,i,w);
            if (std::holds_alternative<Match>(v[i].witness)) append(out.near,i,w);
        }
        auto unique=[&](std::vector<size_t> &list,auto get) {
            std::sort(list.begin(),list.end(),[&](size_t i,size_t j) {
                poll(w);
                return std::pair{get(v[i]),i}<std::pair{get(v[j]),j};
            });
            list.erase(std::unique(list.begin(),list.end(),[&](size_t i,size_t j) {
                poll(w);
                return get(v[i])==get(v[j]);
            }),list.end());
        };
        unique(out.cross,[](Terminal const &t) {
            auto x=std::get<Cross>(t.witness);
            return std::tuple{t.box.first.segment,t.box.second.segment,x.t,x.u};
        });
        unique(out.joint,[](Terminal const &t) {
            auto [a,b]=t.box;
            bool end=std::get<Joint>(t.witness).first_ends;
            return std::tuple{a.segment,b.segment,end?a.b:a.a,end?b.a:b.b};
        });
        // Retain distinct original boxes, even when they restrict to the same
        // submatch. No locator obligation is erased by chaining or trimming.
        unique(out.near,[](Terminal const &t) {
            return std::tuple{sort_key(t),key(t.box.first),key(t.box.second)};
        });
        std::vector<Relation> parts;
        take(w.reserve(out.near.size(),sizeof(Stretch)));
        out.stretches.reserve(out.near.size());
        for (size_t i=0;i<out.near.size();) {
            Stretch s{};
            s.begin=i;
            parts.clear();
            auto const &first=std::get<Match>(v[out.near[i]].witness);
            s.ambiguous=first.ambiguous;
            append(parts,take(correspondence(first,w)),w);
            ++i;
            while (!s.ambiguous && i<out.near.size()) {
                auto const &z=std::get<Match>(v[out.near[i]].witness);
                if (z.ambiguous || z.a.segment!=first.a.segment || z.b.segment!=first.b.segment ||
                    z.reverse!=first.reverse) break;
                auto const &last=*parts.back();
                Traversal a{z.a.segment,last.a.to,z.a.a},b{z.b.segment,last.b.to,z.reverse?z.b.b:z.b.a};
                if (a.to<a.from || (z.reverse?b.to>b.from:b.to<b.from)) break;
                if (a.to!=a.from || b.to!=b.from) {
                    auto gap=Interval(radius(p,a,w))+Interval(radius(p,b,w));
                    if (gap.hi>p.eps/8) break;
                    double tube=(Interval(last.tube)+gap).hi;
                    if (tube> (Interval(p.eps)*Interval(1.125)).lo) break;
                    append(parts,take(connector(a,b,tube,w)),w);
                }
                append(parts,take(correspondence(z,w)),w);
                ++i;
            }
            s.end=i;
            s.map=balanced(parts,0,parts.size(),w);
            classify(p,s,w);
            append(out.stretches,std::move(s),w);
        }
        take(w.poll());
        return out;
    });
}
} // namespace Proof::GK
