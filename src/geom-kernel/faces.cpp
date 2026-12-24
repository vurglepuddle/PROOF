// SPDX-License-Identifier: GPL-2.0-or-later
#include "face-detail.h"
#include <format>

namespace Proof::GK::Detail {
namespace {
void require(bool ok,char const *what)
{
    if (!ok) fail(Status::NumericalFailure,what);
}
}

void walks(Scene const &s,Topology &t,Work &w)
{
    auto &d=s.strict.disks;
    size_t n=s.e.parts.size()*2;
    require(n==d.strands.size() && n==d.rotation.size(),"half-edge count");
    t.sides=storage<Side>(n,w);
    t.walk=storage<size_t>(n,w,absent);
    for (size_t v=0;v<d.nodes.size();++v) {
        poll(w);
        auto &u=d.nodes[v];
        for (size_t j=u.first;j<u.last;++j) {
            size_t h=d.rotation[j];
            require(h<n && t.walk[h]==absent && d.strands[h].vertex==v,"outgoing permutation");
            t.walk[h]=v;
            auto &a=t.sides[h];
            a.origin=v; a.twin=h^1; a.geometry=h/2; a.reversed=h%2;
            a.component=absent;
            t.sides[h^1].next=d.rotation[j==u.first?u.last-1:j-1];
        }
    }
    // Traverse the permutation and the twin involution. A vertex has one
    // cyclic star, hence exactly one occurrence of its first outgoing side.
    std::vector<size_t> stack;
    auto push=[&](size_t h,size_t id){
        auto &a=t.sides[h];
        if (a.component==absent) {
            a.component=id;
            take(w.queue(stack.size()+1));
            append(stack,h,w);
        }
        require(a.component==id,"inconsistent component");
    };
    for (size_t h=0;h<n;++h) {
        poll(w);
        if (t.sides[h].component!=absent) continue;
        Component c{h,0,0,0,absent,vector_box(d.nodes[t.sides[h].origin].centre)};
        size_t id=t.components.size();
        push(h,id);
        while (!stack.empty()) {
            poll(w);
            size_t k=stack.back(); stack.pop_back();
            auto &a=t.sides[k];
            auto &v=d.nodes[a.origin];
            require(t.walk[k]!=absent && t.sides[a.twin].twin==k && a.next<n &&
                    t.sides[a.next].origin==t.sides[a.twin].origin,"twin or predecessor");
            ++c.sides;
            c.vertices+=d.rotation[v.first]==k;
            push(a.next,id); push(a.twin,id);
            t.walk[k]=absent;
        }
        append(t.components,c,w);
    }
    for (auto &node:d.parts) if (node.left==node.right) {
        poll(w);
        auto &c=t.components[t.sides[2*node.left].component];
        c.box=combined(c.box,node.box);
    }
    append(t.cells,Cell{},w);
    for (size_t h=0;h<n;++h) {
        if (t.walk[h]!=absent) continue;
        auto id=t.sides[h].component;
        auto &c=t.components[id];
        bool tree=c.vertices==1+c.sides/2;
        IPoint origin=vector_box(d.nodes[t.sides[h].origin].centre);
        Walk u{h,id,{}};
        ++c.walks;
        size_t k=h;
        do {
            poll(w);
            require(t.walk[k]==absent && t.sides[k].component==id,"walk coverage");
            t.walk[k]=t.walks.size();
            if (!tree) {
                auto a=integral(s.strict.exterior.segments[k/2],origin,w);
                u.area=u.area+(k%2?-a:a);
            }
            k=t.sides[k].next;
        } while (k!=h);
        if (tree || u.area.negative()) {
            require(c.outer==absent,"multiple exterior walks");
            c.outer=t.walks.size();
        } else {
            if (!u.area.positive()) {
                auto pt=d.nodes[t.sides[h].origin].centre;
                throw Failure{Status::Unsupported,std::format("walk area [{},{}] at ({},{})",u.area.lo,u.area.hi,pt[0],pt[1])};
            }
            u.face=t.cells.size();
            append(t.cells,Cell{},w);
        }
        append(t.walks,u,w);
    }
    for (auto &c:t.components) {
        poll(w);
        require(c.vertices+c.walks==2+c.sides/2 && c.outer!=absent,"component Euler or exterior");
    }
    for (size_t k=0;k<n;++k) {
        poll(w);
        auto &c=t.components[t.sides[k].component];
        require(t.walk[k]!=absent,"unvisited side");
        if (c.walks==1) {
            // Includes a retraced, cancelling region. Check the exact
            // integral cancellation by incidence; wind also requires zero jump.
            require(t.walk[k^1]==t.walk[k],"non-retraced tree");
        }
    }
}

void nest(Topology &t,Rays &r)
{
    auto &w=r.w;
    auto &d=r.s.strict.disks;
    // Only a component enclosing this vertex can be a parent. Of those
    // enclosing it, the first encountered must be the innermost. A first
    // hit on a negative walk rules that component out, even if the ray
    // subsequently enters it many times.
    if (t.components.size()>1) for (size_t i=0;i<t.components.size();++i) {
        auto &c=t.components[i];
        size_t h=c.start;
        for (;;) {
            auto q=d.nodes[t.sides[h].origin].centre;
            if (r.cast(vector_box(q),false,i)) {
                ++r.serial;
                for (auto &x:r.hits) {
                    size_t k=2*x.segment+(x.sign<0),j=t.sides[k].component;
                    if (r.visited[j]==r.serial) continue;
                    r.visited[j]=r.serial;
                    auto f=t.walks[t.walk[k]].face;
                    if (t.walk[k]!=t.components[j].outer) {
                        t.walks[c.outer].face=f;
                        break;
                    }
                }
                break;
            }
            h=t.sides[h].next;
            if (h==c.start)
                throw Failure{Status::Unsupported,std::format("no certified nesting ray at ({},{})",q[0],q[1])};
        }
    }
    for (auto &u:t.walks) {
        auto &cell=t.cells[u.face];
        append(cell.walks,u.start,w);
        cell.area=cell.area+u.area;
        auto h=u.start;
        do {
            poll(w);
            t.sides[h].face=u.face;
            h=t.sides[h].next;
        } while (h!=u.start);
    }
    for (size_t f=1;f<t.cells.size();++f)
        if (!t.cells[f].area.positive()) fail(Status::Unsupported,"uncertain nested face area");
}
}
