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
[[noreturn]] void located(Work &w,Pieces const &p,Occurrence const &o,Failure f)
{
    w.site.source=o.at.segment;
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
    } catch (Failure &f) { located(w,p,{at,box},std::move(f)); }
}

void BuilderEvents::seed(Cover const &cover,std::span<size_t const> revoke)
{
    for (size_t i=0;i<p.segments.size();++i) {
        cut({i,0});
        auto end=cut({i,1});
        if (auto n=p.segments[i].next)
            append(e.links,Link{LinkKind::Anchor,end,cut({*n,0}),0,i},w);
    }
    if (cover.radial_pairs) for (size_t i=0;i<cover.centres.size();++i) {
        auto j=cover.centres[i];
        if (j==SIZE_MAX || j==i) continue;
        auto endpoint=[&](size_t k){return cut({k/2,double(k%2)});};
        append(e.links,Link{LinkKind::Joint,endpoint(i),endpoint(j),0,SIZE_MAX},w);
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
        if (eta>cap) located(w,p,e.cuts[x],{Status::Unsupported,"contact residual"});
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
            for (int j=0;j<(touch || s.gap.decision==Gap::Decision::OneRoot || s.gap.decision==Gap::Decision::Fan?1:s.contact==Contact::TwoRoots?2:0);++j) {
                auto g=s.gap.links[j];
                link(touch?LinkKind::T:LinkKind::R,{a.segment,g.t},{b.segment,g.u},i,p.eps/(touch?2:16));
            }
            continue;
        }
        if (s.opposed) {
            auto &g=s.gap.links[0];
            link(LinkKind::S,{a.segment,g.t},{b.segment,g.u},i,p.eps/16);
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
    // Localize the influence of a moved end where a long, nearly
    // coincident arc peels away from its bundle. Additional source cuts
    // carry no links. They participate in normal closure and all proofs.
    for (auto &run:e.runs) {
        auto &s=contacts.stretches[run.stretch];
        auto &x=p.segments[s.map->a.segment].arc,&y=p.segments[s.map->b.segment].arc;
        if (!x || !y || !x->circular || !y->circular) continue;
        auto gap=take(norm(x->c-y->c));
        if (gap.lo<=p.eps || gap.hi>take(norm(x->u)).lo/1024) continue;
        for (auto tie:run.ties) {
            auto &l=e.cuts[tie.a],&r=e.cuts[tie.b];
            if (distance(l.box,r.box)<p.eps/32) continue;
            for (auto id:{tie.a,tie.b}) {
                auto a=e.cuts[id].at;
                if (!p.segments[a.segment].arc || a.t==0 || a.t==1) continue;
                auto side=id==tie.a?s.map->a:s.map->b;
                bool right=a.t==std::max(side.from,side.to);
                auto i=index.find(a);
                auto stop=(right?std::next(i):std::prev(i))->first.t;
                // Proposal only. No displacement or separation is inferred
                // from the chosen fraction of the original angular sweep.
                double b=a.t+(right?0x1p-13:-0x1p-13);
                if (right?b<stop:b>stop) cut({a.segment,b});
            }
        }
    }
    if (!revoke.empty()) fail(Status::InvalidInput,"revocation order or index");
}
} // namespace Proof::GK::Detail
