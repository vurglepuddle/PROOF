// SPDX-License-Identifier: GPL-2.0-or-later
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
    auto anchor=[&](Segment const &z,bool last) {
        auto &r=z.source;
        auto &path=in.operands[r.operand].paths[r.path];
        size_t t=r.segment+last;
        return t?path.commands[t-1].end:path.start;
    };
    if (anchor(u,end)!=anchor(v,y!=0)) return;
    for (unsigned l=0;l<6;++l)
        if (in.operands[u.source.operand].to_kernel[l]!=in.operands[v.source.operand].to_kernel[l]) return;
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
