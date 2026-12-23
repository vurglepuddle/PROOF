// SPDX-License-Identifier: GPL-2.0-or-later
#include "stretches.h"
#include "checked.h"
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
