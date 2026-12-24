// SPDX-License-Identifier: GPL-2.0-or-later
#include "event-detail.h"
#include "dd.h"
#include <format>

namespace Proof::GK::Detail {
double distance(IPoint a,IPoint b)
{
    // Preserve equality at a closed threshold for exact axis-aligned data.
    auto equal=[](Interval x,Interval y) { return x.lo==x.hi && x.lo==y.lo && x.lo==y.hi; };
    for (int i=0;i<2;++i) {
        if (equal(a.x,b.x) && a.y.lo==a.y.hi && b.y.lo==b.y.hi) {
            auto d=take(two_sum(a.y.lo,-b.y.lo));
            if (!d.lo) return std::abs(d.hi);
        }
        std::swap(a.x,a.y);
        std::swap(b.x,b.y);
    }
    return take(norm(a-b)).hi;
}
[[noreturn]] void located(Pieces const &p,Occurrence const &o,Failure f)
{
    auto &s=p.segments[o.at.segment].source;
    auto q=centre(o.box);
    f.detail+=std::format(" at operand {}, path {}, command {}, parameter {}, page ({}, {})",
                          s.operand,s.path,s.segment,o.at.t,q[0],q[1]);
    throw f;
}

void BuilderEvents::push(Index &table,Place at,size_t id)
{
    // Account for the ordered tree links, colour and alignment as well as the entry.
    take(w.reserve(1,sizeof(Index::value_type)+5*sizeof(void *)));
    table.emplace(at,id);
}

size_t BuilderEvents::cut(Place at,bool partner)
{
    poll(w);
    if (auto it=index.find(at);it!=index.end()) return it->second;
    auto box=take(evaluate(p,at.segment,at.t,w));
    size_t id=e.cuts.size();
    try {
        take(w.charge(Cost::Cut));
        push(index,at,id);
        if (partner) push(insertions,at,id);
        append(e.cuts,Occurrence{at,box},w);
        return id;
    } catch (Failure &f) { located(p,{at,box},std::move(f)); }
}

void BuilderEvents::seed(Cover const &cover,std::span<size_t const> revoke)
{
    for (size_t i=0;i<p.segments.size();++i) {
        cut({i,0});
        auto end=cut({i,1});
        if (auto n=p.segments[i].next)
            append(e.links,Link{LinkKind::Anchor,end,cut({*n,0}),0,i},w);
    }
    for (auto i:contacts.joint) {
        auto &r=cover.leaves[i];
        bool end=std::get<Joint>(r.witness).first_ends;
        auto [a,b]=r.box;
        auto x=cut({a.segment,end?a.b:a.a});
        auto y=cut({b.segment,end?b.a:b.b});
        append(e.links,Link{LinkKind::Joint,x,y,0,i},w);
    }
    auto link=[&](LinkKind kind,Place a,Place b,size_t evidence,double cap) {
        auto x=cut(a),y=cut(b);
        auto eta=distance(e.cuts[x].box,e.cuts[y].box);
        if (eta>cap) located(p,e.cuts[x],{Status::Unsupported,"contact residual"});
        append(e.links,Link{kind,x,y,eta,evidence},w);
        return Tie{x,y};
    };
    for (auto i:contacts.cross) {
        auto &r=cover.leaves[i];
        auto x=std::get<Cross>(r.witness);
        link(LinkKind::X,{r.box.first.segment,x.t},{r.box.second.segment,x.u},i,p.eps/64);
    }
    for (size_t i=0;i<contacts.stretches.size();++i) {
        poll(w);
        auto &s=contacts.stretches[i];
        auto a=s.map->a,b=s.map->b;
        bool restore=!revoke.empty() && revoke.front()==i;
        // A shared convex proof can cover a short submatch of a
        // longer band. Revocation restores its original S link too.
        bool conditional=s.gap.decision!=Gap::Decision::Bundle;
        if (restore) {
            if (!conditional) fail(Status::InvalidInput,"revocation of unconditional contact");
            revoke=revoke.subspan(1);
        }
        if (conditional && !restore) {
            append(e.conditional,i,w);
            bool touch=s.contact==Contact::Touch;
            for (int j=0;j<(touch?1:s.contact==Contact::TwoRoots?2:0);++j) {
                auto g=s.gap.links[j];
                link(touch?LinkKind::T:LinkKind::R,{a.segment,g.t},{b.segment,g.u},i,p.eps/(touch?2:16));
            }
            continue;
        }
        auto first=link(LinkKind::S,{a.segment,a.from},{b.segment,b.from},i,p.eps);
        if (s.short_pair) continue;
        auto last=link(LinkKind::S,{a.segment,a.to},{b.segment,b.to},i,p.eps);
        Run run{i,{}};
        append(run.ties,first,w);
        append(run.ties,last,w);
        append(e.runs,std::move(run),w);
    }
    if (!revoke.empty()) fail(Status::InvalidInput,"revocation order or index");
}
} // namespace Proof::GK::Detail
