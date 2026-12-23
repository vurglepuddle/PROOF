// SPDX-License-Identifier: GPL-2.0-or-later
#include "event-detail.h"
#include <algorithm>

namespace Proof::GK {
namespace {
using namespace Detail;
constexpr size_t none=size_t(-1);
struct Group {
    size_t parent,last,rep,count=1,next=none;
    size_t drop=none,node=none;
    double diameter=0;
};

struct Classes {
    Pieces const &p;
    Work &w;
    Vertices &out;
    std::vector<Group> g;
    auto const &cut(size_t i) const { return out.events.cuts[i]; }
    size_t root(size_t i) {
        while (g[i].parent!=i) {
            g[i].parent=g[g[i].parent].parent;
            i=g[i].parent;
        }
        return i;
    }
    size_t representative(size_t a,size_t b) const {
        auto key=[&](size_t i) { return std::pair{!cut(i).anchor(),cut(i).at}; };
        return key(a)<key(b)?a:b;
    }
    size_t join(size_t a,size_t b) {
        if (a==b) return a;
        if (g[a].count<g[b].count) std::swap(a,b);
        g[g[a].last].next=b;
        g[a].last=g[b].last;
        g[a].rep=representative(g[a].rep,g[b].rep);
        g[a].count+=g[b].count;
        g[b].parent=a;
        return a;
    }
    double apart(size_t i,size_t j) {
        step<Cost::Pair>(w);
        return distance(cut(i).box,cut(j).box);
    }
    Point position(size_t rep) const { return centre(cut(rep).box); }
    double radius(size_t i,size_t j,IPoint q) {
        auto a=cut(i).at,b=cut(j).at;
        if (auto &e=p.segments[a.segment].arc;e &&
            (abs(e->theta_b-e->theta_a)*(Interval(b.t)-Interval(a.t))).hi>=2)
            return std::numeric_limits<double>::infinity(); // no optional long-arc drop
        auto v=take(restrict_piece(p,{a.segment,a.t,b.t},w));
        double r=0;
        for (auto x:v.bounds.points()) r=std::max(r,distance(x,q));
        return r;
    }
    bool fits(size_t a,IPoint q) {
        for (size_t i=a;i!=none;i=g[i].next) {
            step<Cost::Candidate>(w);
            if (distance(cut(i).box,q)>2*p.eps) return false;
            if (g[i].drop!=none && radius(i,g[i].drop,q)>2*p.eps) return false;
        }
        return true;
    }
    void check(size_t a) {
        for (size_t i=a;i!=none;i=g[i].next) {
            poll(w);
            for (size_t j=g[i].next;j!=none;j=g[j].next) {
                g[a].diameter=std::max(g[a].diameter,apart(i,j));
                if (g[a].diameter>2*p.eps)
                    located(p,cut(j),{Status::Unsupported,"degenerate cluster"});
            }
        }
        if (!fits(a,vector_box(position(g[a].rep))))
            located(p,cut(g[a].rep),{Status::Unsupported,"degenerate cluster"});
    }
    void consider(size_t i,size_t j) {
        auto a=root(i),b=root(j);
        // A straight interval tied back to the same node has no loop
        // geometry. It still needs a charged drop. Keep possible curved
        // self-loops even when their control hull happens to be tiny.
        auto &s=p.segments[cut(i).at.segment];
        if (a==b && !s.point && (s.arc || s.degree!=1)) return;
        if (take(norm(cut(i).box-cut(j).box)).lo>p.eps/2 || radius(i,j,cut(i).box)>p.eps/2) return;
        auto q=vector_box(position(representative(g[a].rep,g[b].rep)));
        double d=std::max(g[a].diameter,g[b].diameter);
        if (a!=b) for (size_t x=a;x!=none;x=g[x].next) for (size_t y=b;y!=none;y=g[y].next) {
            d=std::max(d,apart(x,y));
            if (d>2*p.eps) return;
        }
        if (radius(i,j,q)>2*p.eps || !fits(a,q) || !fits(b,q)) return;
        g[i].drop=j;
        g[join(a,b)].diameter=d;
    }
    void build(bool contract) {
        auto &e=out.events;
        size_t n=e.cuts.size();
        take(w.reserve(n,sizeof(Group)+sizeof(size_t)));
        g.reserve(n);
        out.vertex.resize(n);
        for (size_t i=0;i<n;++i) { poll(w); g.push_back({i,i,i}); }
        for (auto &l:e.links) { poll(w); join(root(l.a),root(l.b)); }
        for (size_t i=0;i<n;++i) if (g[i].parent==i) check(i);
        // Order includes both sides of each declared seam. Their endpoints
        // are already tied, so each nonempty interval is on a single segment.
        if (contract) for (size_t k=1;k<n;++k) {
            poll(w);
            auto i=e.order[k-1],j=e.order[k];
            if (cut(i).at.segment==cut(j).at.segment) consider(i,j);
        }
        for (size_t i:e.order) {
            poll(w);
            auto &r=g[root(i)];
            if (r.node==none) {
                r.node=out.nodes.size();
                append(out.nodes,Vertex{r.rep,position(r.rep),r.diameter,0},w);
            }
            out.vertex[i]=r.node;
            auto &v=out.nodes[r.node];
            auto q=vector_box(v.position);
            v.shift=std::max(v.shift,distance(cut(i).box,q));
            if (g[i].drop!=none) {
                auto j=g[i].drop;
                append(out.dropped,Drop{i,j,radius(i,j,q)},w);
            }
        }
    }
};
}

Result<Vertices> vertices(Pieces const &p,Cover const &cover,Contacts const &c,Work &w,VertexOptions options)
{
    return Detail::checked([&] {
        Detail::poll(w);
        Detail::BuilderEvents builder{p,c,w,{},{},{}};
        builder.seed(cover,options.revoke);
        builder.close();
        Vertices out;
        out.events=std::move(builder.e);
        Classes{p,w,out,{}}.build(options.contract);
        Detail::poll(w);
        return out;
    });
}
} // namespace Proof::GK
