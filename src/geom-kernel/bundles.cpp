// SPDX-License-Identifier: GPL-2.0-or-later
#include "bundles.h"
#include "event-detail.h"
#include <algorithm>

namespace Proof::GK {
namespace {
using namespace Detail;
constexpr size_t none=size_t(-1);
struct Atom {
    size_t first,last,head=none,owner=none,parent=none;
    bool reverse=false,affine=true;
    Relation map{}; // one root-to-member traversal
};
struct Arc { size_t proof,to,next; bool inverse; };

struct Build {
    InputSet const &input;
    Pieces const &p;
    Contacts const &contacts;
    Vertices const &v;
    Work &w;
    Bundles out{};
    std::vector<Atom> atoms{};
    std::vector<size_t> after{},next_cut{},queue{};
    std::vector<Arc> arcs{};

    auto const &cut(size_t i) const { return v.events.cuts[i]; }
    [[noreturn]] void refuse(size_t i,char const *why) const {
        located(w,p,cut(i),{Status::Unsupported,why});
    }
    Traversal span(size_t i,size_t j) const {
        auto a=cut(i).at,b=cut(j).at;
        if (a.segment!=b.segment) refuse(i,"bundle changes segment");
        return {a.segment,a.t,b.t};
    }
    Traversal traversal(Atom const &a) const {
        return a.reverse?span(a.last,a.first):span(a.first,a.last);
    }
    void ranges() {
        auto &order=v.events.order;
        take(w.reserve(order.size(),2*sizeof(size_t)));
        // Every atom starts at a distinct cut. Avoid paying and copying
        // successive powers of two on large, densely crossed inputs.
        take(w.reserve(order.size(),sizeof(Atom)));
        atoms.reserve(order.size());
        after.assign(order.size(),none);
        next_cut.assign(order.size(),none);
        size_t next=0;
        for (size_t k=1;k<order.size();++k) {
            poll(w);
            auto i=order[k-1],j=order[k];
            if (cut(i).at.segment!=cut(j).at.segment) continue;
            next_cut[i]=j;
            if (next<v.dropped.size() && v.dropped[next].first==i) {
                if (v.dropped[next++].last!=j || v.vertex[i]!=v.vertex[j]) refuse(i,"invalid drop");
                continue;
            }
            take(w.charge(Cost::Edge));
            after[i]=atoms.size();
            append(atoms,Atom{i,j},w);
        }
        if (next!=v.dropped.size()) fail(Status::InvalidInput,"drop order");
    }
    size_t atom(size_t i,size_t j) const {
        if (i==j) return none;
        if (cut(i).at.t>cut(j).at.t) std::swap(i,j);
        if (next_cut[i]!=j) refuse(i,"bundle skipped a cut");
        return after[i];
    }
    void link(size_t stretch,Tie start,Tie end) {
        auto a=span(start.a,end.a),b=span(start.b,end.b);
        auto &m=contacts.stretches[stretch].map;
        if (v.vertex[start.a]!=v.vertex[start.b] || v.vertex[end.a]!=v.vertex[end.b])
            refuse(start.a,"untied bundle ends");
        auto i=atom(start.a,end.a),j=atom(start.b,end.b);
        if ((a.from!=a.to && (a.from<a.to)!=(m->a.from<m->a.to)) ||
            (b.from!=b.to && (b.from<b.to)!=(m->b.from<m->b.to)))
            refuse(start.a,"inconsistent bundle traversal");
        size_t id=out.proofs.size();
        Relation restricted;
        try {
            restricted=atomic_map(p,m,a,b,w);
        } catch (Failure &f) { located(w,p,cut(start.a),std::move(f)); }
        append(out.proofs,BundleProof{stretch,restricted},w);
        if (i==none && j==none) return;
        if (i==none || j==none) {
            // An actual pause has no atom or winding of its own. Both
            // ends of the moving interval are tied to the held occurrence.
            // Leave that loop in the graph, with its restricted proof.
            if (a.from==a.to || b.from==b.to) return;
            refuse(i==none?start.b:start.a,"unpaired surviving interval");
        }
        auto add=[&](size_t x,size_t y,bool inv) {
            size_t first=arcs.size();
            append(arcs,Arc{id,y,atoms[x].head,inv},w);
            atoms[x].head=first;
        };
        add(i,j,false);
        add(j,i,true);
    }
    void connect() {
        for (auto &run:v.events.runs) {
            auto &m=*contacts.stretches[run.stretch].map;
            auto &t=run.ties;
            if (t.empty()) fail(Status::InvalidInput,"missing bundle ties");
            if (t.size()<2 || span(t.front().a,t.back().a)!=m.a || span(t.front().b,t.back().b)!=m.b)
                refuse(t.front().a,"incomplete bundle coverage");
            for (size_t i=1;i<t.size();++i) {
                step<Cost::Candidate>(w);
                link(run.stretch,t[i-1],t[i]);
            }
        }
    }
    void visit(size_t root,Atom const &a,Arc step) {
        auto &b=atoms[step.to];
        if (a.parent==step.proof || b.parent==step.proof) return;
        auto &proof=out.proofs[step.proof];
        auto m=step.inverse?take(transpose_map(proof.map,w)):proof.map;
        if (m->a!=traversal(a)) m=take(reverse_map(m,w));
        if (m->a!=traversal(a)) refuse(a.first,"inconsistent link direction");
        if (b.owner!=none) {
            if (b.owner!=root || traversal(b)!=m->b) refuse(a.first,"inconsistent bundle orientation");
            // Extra links have their own verified restrictions. Spread and
            // the homotopy exclusively use the synchronized tree below.
            return;
        }
        b.owner=root;
        b.parent=step.proof;
        b.reverse=m->b.from>m->b.to;
        if (traversal(b)!=m->b) refuse(a.first,"inconsistent member range");
        b.affine=a.affine && affine_pair(p,m,w);
        b.map=a.map?take(compose(a.map,m,w)):m;
        take(w.queue(queue.size()+1));
        append(queue,step.to,w);
    }
    // Attach one new member at a time, synchronizing pauses on its tree
    // parent. Every pair can follow that tree through the canonical member.
    // For affine pairs the same traversal also admits a direct hull proof.
    double spread(Atom const &a,Atom const &b) {
        step<Cost::Pair>(w);
        double x=a.map?a.map->tube:0,y=b.map?b.map->tube:0;
        double upper=!x?y:!y?x:(Interval(x)+Interval(y)).hi;
        if (upper>2*p.eps) {
            auto u=traversal(a),v=traversal(b);
            auto h=[&](Traversal r) {
                auto z=r.domain();
                return take(restrict_piece(p,{r.segment,z.lo,z.hi},w)).bounds;
            };
            auto left=h(u),right=h(v);
            // Every difference of two convex combinations is a convex
            // combination of pair differences (product coefficients).
            double any=0;
            for (auto x:left.points()) for (auto y:right.points()) any=std::max(any,distance(x,y));
            upper=std::min(upper,any);
            if (a.affine && b.affine && !p.segments[u.segment].arc && !p.segments[v.segment].arc)
                upper=std::min(upper,paired_controls(left,right,a.reverse!=b.reverse));
        }
        if (!(upper<=2*p.eps)) refuse(b.first,"unproved bundle spread");
        return upper;
    }
    void edge(size_t root) {
        auto &a=atoms[root];
        a.owner=root;
        queue.clear();
        take(w.queue(1));
        append(queue,root,w);
        for (size_t k=0;k<queue.size();++k) {
            auto &b=atoms[queue[k]];
            for (size_t i=b.head;i!=none;i=arcs[i].next) {
                step<Cost::Candidate>(w);
                visit(root,b,arcs[i]);
            }
        }
        std::sort(queue.begin(),queue.end(),[&](size_t x,size_t y){ poll(w); return x<y; });
        size_t first=out.members.size(),weights=out.weights.size();
        double diameter=0;
        for (size_t k=0;k<queue.size();++k) {
            poll(w);
            auto &b=atoms[queue[k]];
            auto start=b.reverse?b.last:b.first,end=b.reverse?b.first:b.last;
            if (v.vertex[start]!=v.vertex[a.first] || v.vertex[end]!=v.vertex[a.last])
                refuse(b.first,"bundle end class mismatch");
            for (size_t j=0;j<k;++j) diameter=std::max(diameter,spread(atoms[queue[j]],b));
            auto z=cut(b.first).at;
            auto s=p.segments[z.segment].source;
            if (s.operand>=input.operands.size() || input.operands[s.operand].tag!=s.tag)
                fail(Status::InvalidInput,"bundle source snapshot");
            if (s.map || s.reversed || s.t0!=0 || s.t1!=1) refuse(b.first,"inherited source needs composition");
            s.t0=z.t; s.t1=cut(b.last).at.t;
            s.map=b.map;
            s.reversed=b.reverse;
            append(out.members,Member{start,end,s},w);
            if (weights==out.weights.size() || out.weights.back().operand!=s.operand)
                append(out.weights,Weight{s.operand,0},w);
            if (!input.operands[s.operand].cutter) out.weights.back().winding+=b.reverse?-1:1;
        }
        append(out.edges,BundleEdge{first,out.members.size(),weights,out.weights.size(),diameter},w);
    }
};
}

Result<Bundles> bundles(InputSet const &in,Pieces const &p,Contacts const &c,Vertices const &v,Work &w)
{
    return Detail::checked([&] {
        Detail::poll(w);
        Build b{in,p,c,v,w};
        b.ranges();
        b.connect();
        // One member per atom. Each edge and each nonempty weight
        // range consumes at least one such member.
        auto n=b.atoms.size();
        Detail::take(w.reserve(n,sizeof(Member)+sizeof(BundleEdge)+sizeof(Weight)));
        b.out.members.reserve(n);
        b.out.edges.reserve(n);
        b.out.weights.reserve(n);
        for (size_t i=0;i<b.atoms.size();++i) {
            Detail::poll(w);
            if (b.atoms[i].owner==none) b.edge(i);
        }
        Detail::poll(w);
        return std::move(b.out);
    });
}
} // namespace Proof::GK
