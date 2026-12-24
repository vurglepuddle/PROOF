// SPDX-License-Identifier: GPL-2.0-or-later
#include "extract-detail.h"
#include <numeric>

namespace Proof::GK::Detail {
namespace {
void require(bool ok,char const *why) { if (!ok) fail(Status::Unsupported,why); }
}

void delta(Selection const &q,Output const &o,Diagnostics &d)
{
    auto &a=q.a;
    auto &w=q.w;
    // Erasure and ordered, exactly collinear axis subdivisions are
    // restrictions of the same embedded set. Retain the old cuts as
    // virtual joints. No disk, absence proof or face query is moved.
    if (!o.changed && !w.limits.fresh_validation) return;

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
    auto m=take(strict_map(e,v,b,a.p.eps,w));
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
    auto link=[&](size_t x,size_t y) {
        require((forward[x]==absent || forward[x]==y) && (back[y]==absent || back[y]==x),"changed face partition");
        forward[x]=y; back[y]=x;
    };
    link(root(0),0);
    for (size_t h=0;h<s.size();++h) {
        step<Cost::Candidate>(w);
        auto [use,span]=o.portions[h];
        if (use==absent) continue;
        link(root(s[h].face),fresh.sides[use].face);
        size_t k=s[h].next;
        while (o.portions[k].use==absent) {step<Cost::Candidate>(w); k=s[k^1].next;}
        if (span.to==1)
            require(o.ends[fresh.sides[use].next]==k,"rotation changed after splice");
        else require(o.portions[k].use==use && o.portions[k].span.from==span.to,"splice incidence");
    }
    for (size_t i=0;i<group.size();++i) {
        poll(w);
        require(forward[root(i)]!=absent,"missing selected cell");
    }
    for (auto i:back) require(i!=absent,"unexpected selected cell");
    // Winding labels belong to the immutable original map. Its selected
    // face classes descend through this bijection; unoriented erasure
    // does not assert constancy of individual *operand* windings.
    d.revalidated=e.parts.size();
}
}
