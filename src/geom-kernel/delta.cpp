// SPDX-License-Identifier: GPL-2.0-or-later
#include "extract-detail.h"
#include <numeric>

namespace Proof::GK::Detail {
namespace {
void require(bool ok,char const *why) { if (!ok) fail(Status::Unsupported,why); }
}

bool delta(Selection const &q,Output const &o,Diagnostics &d,std::span<unsigned char> blocked,bool backwards)
{
    auto &a=q.a;
    auto &w=q.w;
    // Erasure and ordered, exactly collinear axis subdivisions are
    // restrictions of the same embedded set. Retain the old cuts as
    // virtual joints. No disk, absence proof or face query is moved.
    if (!o.changed && !w.limits.fresh_validation) return true;

    // Otherwise invalidate globally. The projection to the old map
    // below checks the complete new rotation and the face equivalence
    // relation (including nesting), not just each edge in isolation.
    auto &s=a.t.sides;
    auto ids=storage<size_t>(a.nodes.size(),w,absent);
    Vertices v;
    auto node=[&](size_t h) {
        auto key=s[h].origin;
        auto &id=ids[key];
        if (id==absent) {
            id=v.nodes.size();
            append(v.nodes,EventVertex{id,a.nodes[key].position,0,0},w);
            append(v.vertex,id,w);
        }
        return id;
    };
    Bundles b;
    Emission e;
    e.magnitude=a.e.magnitude;
    take(w.reserve(o.arcs.size(),sizeof(ArcReadback)));
    e.arcs=o.arcs;
    for (size_t i=0;i<o.edges.size();++i) {
        poll(w);
        auto h=o.ends[2*i],j=o.ends[2*i+1];
        append(b.members,Member{node(h),node(j),a.edges[h/2].sources.front()},w);
        append(b.edges,BundleEdge{i,i+1,0,0,0},w);
        append(e.begin,i,w);
        auto part=o.edges[i];
        part.edge=i;
        append(e.parts,part,w);
    }
    append(e.begin,e.parts.size(),w);
    StrictFaults faults;
    faults.backwards=backwards;
    // Keep the original proposal partition. Mark all chains touching
    // the reported parts or vertices, including the opposite uses.
    // No fresh topology may consume a rejected disk or pair proof.
    auto discard=[&] {
        for (size_t i=0;i<faults.parts.size();++i) {
            poll(w);
            if (faults.parts[i]) {
                faults.vertices[b.members[i].first]=1;
                faults.vertices[b.members[i].last]=1;
            }
        }
        for (auto i:o.proposals) {
            poll(w);
            auto &x=b.members[i];
            if (!faults.vertices[x.first] && !faults.vertices[x.last]) continue;
            blocked[o.ends[2*i]/2]=blocked[o.ends[2*i+1]/2]=1;
            ++d.blocked;
        }
        return false;
    };
    auto test=strict_map(e,v,b,a.p.eps,w,blocked.empty()?nullptr:&faults);
    if (!test && !blocked.empty() && (test.status==Status::Unsupported || test.status==Status::NumericalFailure)) {
        d.predicate=test.detail;
        return discard();
    }
    auto m=take(std::move(test));
    Topology fresh;
    Scene scene{*a.input,a.p,a.cover,a.contacts,v,b,e,m};
    walks(scene,fresh,w);
    Rays rays(scene,fresh,w);
    nest(fresh,rays);
    auto group=storage<size_t>(a.t.cells.size(),w);
    std::iota(group.begin(),group.end(),0);
    auto root=[&](size_t i) {
        while (i!=group[i]) {poll(w); i=group[i]=group[group[i]];}
        return i;
    };
    // Erased edges glue adjacent cells. Every new region must name
    // exactly one glued cell, and conversely, with the same exterior.
    for (size_t h=0;h<s.size();h+=2) {
        poll(w);
        if (o.portions[h].use==absent) group[root(s[h].face)]=root(s[h+1].face);
    }
    auto forward=storage<size_t>(group.size(),w,absent),back=storage<size_t>(fresh.cells.size(),w,absent);
    bool changed=false;
    // A disagreement implicates every incidence of the ambiguous
    // class, not just the last edge that happened to visit it.
    constexpr size_t conflict=absent-1;
    auto link=[&](size_t x,size_t y) {
        if (forward[x]!=absent && forward[x]!=y) { forward[x]=conflict; changed=true; }
        else forward[x]=y;
        if (back[y]!=absent && back[y]!=x) { back[y]=conflict; changed=true; }
        else back[y]=x;
    };
    link(root(0),0);
    for (size_t h=0;h<s.size();++h) {
        step<Cost::Candidate>(w);
        auto [use,span]=o.portions[h];
        if (use==absent) continue;
        link(root(s[h].face),fresh.sides[use].face);
        size_t k=s[h].next;
        while (o.portions[k].use==absent) {step<Cost::Candidate>(w); k=s[k^1].next;}
        auto next=fresh.sides[use].next;
        if (span.to==1?o.ends[next]!=k:(o.portions[k].use!=use || o.portions[k].span.from!=span.to)) {
            require(!blocked.empty(),"rotation changed after splice");
            faults.parts[use/2]=faults.parts[next/2]=faults.parts[o.portions[k].use/2]=1;
            changed=true;
        }
    }
    for (size_t i=0;i<group.size();++i) {
        poll(w);
        require(forward[root(i)]!=absent,"missing selected cell");
    }
    for (auto i:back) require(i!=absent,"unexpected selected cell");
    // Winding labels belong to the immutable original map. Its selected
    // face classes descend through this bijection; unoriented erasure
    // does not assert constancy of individual *operand* windings.
    if (changed) {
        require(!blocked.empty(),"changed face partition");
        for (size_t h=0;h<s.size();++h) {
            poll(w);
            size_t use=o.portions[h].use;
            if (use!=absent && (forward[root(s[h].face)]==conflict || back[fresh.sides[use].face]==conflict))
                faults.parts[use/2]=1;
        }
        d.predicate="changed face or rotation";
        return discard();
    }
    d.revalidated=e.parts.size();
    return true;
}
}
