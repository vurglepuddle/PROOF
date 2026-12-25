// SPDX-License-Identifier: GPL-2.0-or-later
#include "face-detail.h"
#include <format>
#include <numeric>

namespace Proof::GK::Detail {
namespace {
// Source continuation after closure. Unlike a DCEL successor this does
// not change source when several occurrences share one vertex.
struct Hop { size_t next=absent,edge=absent; bool back=false; };
struct Trace {
    std::vector<Range> parts;
    std::vector<size_t> vertices;
};
struct Replay {
    Scene const &s;
    Work &w;
    Events const &e=s.v.events;
    Disks const &d=s.strict.disks;
    Pieces const &p=s.strict.exterior;
    std::vector<Hop> hops;
    std::vector<size_t> seen;
    Trace a,b;
    size_t id=absent;
    Interval x;
    IPoint axis;

    Replay(Scene const &s,Work &w):s(s),w(w),
        hops(storage<Hop>(2*e.cuts.size(),w)),seen(storage<size_t>(d.nodes.size(),w,absent))
    {
        for (size_t i=0;i<s.b.edges.size();++i) {
            auto &edge=s.b.edges[i];
            for (size_t j=edge.begin;j<edge.end;++j) {
                poll(w);
                auto &m=s.b.members[j];
                bool r=m.source.reversed;
                hops[2*m.first+r]={m.last,i,false};
                hops[2*m.last+!r]={m.first,i,true};
            }
        }
        for (auto &drop:s.v.dropped) {
            hops[2*drop.first].next=drop.last;
            hops[2*drop.last+1].next=drop.first;
        }
        for (auto &l:e.links) if (l.kind==LinkKind::Anchor) {
            poll(w);
            auto u=l.a,v=l.b;
            if (e.cuts[u].at.t==0) std::swap(u,v);
            hops[2*u].next=v;
            hops[2*v+1].next=u;
        }
    }

    [[noreturn]] void reject(char const *what) {
        auto &m=s.contacts.stretches[id].map->a;
        auto &r=s.p.segments[m.segment].source;
        auto q=centre(take(evaluate(s.p,m.segment,m.from,w)));
        throw Failure{Status::Unsupported,std::format("revoke contact {} ({}), operand {} path {} command {} t={} at ({},{})",
            id,what,r.operand,r.path,r.segment,m.from,q[0],q[1])};
    }
    Hop advance(size_t at,bool back) {
        for (size_t j=0;j<=e.cuts.size();++j) {
            step<Cost::Candidate>(w);
            auto h=hops[2*at+back];
            if (h.next==absent) reject("missing continuation");
            if (h.edge!=absent) return h;
            if (s.v.vertex[at]!=s.v.vertex[h.next]) reject("broken drop or seam");
            at=h.next;
        }
        reject("collapsed traversal");
    }
    size_t strand(size_t at,bool back) {
        auto l=advance(at,back);
        return l.back?2*s.e.begin[l.edge+1]-1:2*s.e.begin[l.edge];
    }
    Interval projection(size_t vertex) const {
        return dot(vector_box(d.nodes[vertex].centre),axis);
    }
    bool included(size_t v) const {return !intersection(projection(v),x).is_empty();}
    void local(size_t u,size_t v,int side,bool back) {
        if (side<0) std::swap(u,v);
        auto &l=d.strands[u],&r=d.strands[v];
        auto c=axis*(Interval(back?-1:1));
        if (l.vertex!=r.vertex || u==v || !dot(l.exit,c).positive() || !dot(r.exit,c).positive())
            reject("missing separate outward rays");
        if (cross(l.exit,r.exit).positive()) return;
        auto &disk=d.nodes[l.vertex];
        for (size_t j=disk.proof;j<disk.stop;++j) {
            auto &z=d.proofs[j];
            if (z.earlier==u && z.later==v) return;
        }
        for (auto h:{r.quarter,l.quarter.hi>r.quarter.lo?r.quarter+Interval(4):r.quarter})
            if (h.lo>l.quarter.hi && (h-l.quarter).hi<2) return;
        reject("disk order");
    }
    // Prove strict projection up to the requested end, not necessarily
    // along the remainder of a long primitive beyond the contact domain.
    bool prefix(Trace &out,Range r,bool reverse,bool back) {
        auto dir=s.contacts.stretches[id].gap.axis;
        auto part=take(restrict_piece(p,r,w));
        if (!projects(part.directions,reverse!=back?-dir:dir,Projection::Strict)) {
            if (r.depth>=24) reject("folded graph");
            auto children=take(bisect(r,w));
            return prefix(out,children[reverse],reverse,back) ||
                   prefix(out,children[!reverse],reverse,back);
        }
        append(out.parts,r,w);
        auto last=dot(endpoint(part,!reverse),axis);
        return back?last.hi<x.lo:last.lo>x.hi;
    }
    // A fan has only the side away from its common point.
    bool viewed(bool back) const {
        auto &g=s.contacts.stretches[id].gap;
        return g.decision!=Gap::Decision::Fan || back==g.at_end;
    }
    void trace(Trace &out,size_t at,bool reversed) {
        out.vertices.clear(); out.parts.clear();
        auto v=s.v.vertex[at];
        if (included(v)) append(out.vertices,v,w);
        for (bool back:{false,true}) {
            if (!viewed(back)) continue;
            auto pos=projection(v);
            if (back?pos.hi<x.lo:pos.lo>x.hi) continue;
            auto start=at;
            for (size_t count=0;;++count) {
                if (count>e.cuts.size()) reject("uncovered domain");
                auto h=advance(start,back!=reversed);
                auto lo=s.e.begin[h.edge],hi=s.e.begin[h.edge+1];
                for (size_t k=lo;k<hi;++k) {
                    size_t j=h.back?hi-1-(k-lo):k;
                    if (prefix(out,{j},h.back,back)) goto done;
                    auto z=d.strands[2*j+!h.back].vertex;
                    if (included(z)) append(out.vertices,z,w);
                }
                start=h.next;
            }
            done:;
        }
    }

    size_t before(Traversal a) {
        auto i=std::upper_bound(e.order.begin(),e.order.end(),Place{a.segment,std::min(a.from,a.to)},
                                [&](Place q,size_t j){return q<e.cuts[j].at;});
        if (i==e.order.begin() || e.cuts[i[-1]].at.segment!=a.segment) reject("source index");
        return i[-1];
    }
    Interval height(Trace const &z) {
        auto target=std::midpoint(x.lo,x.hi);
        Interval answer=Interval::empty();
        auto sample=[&](auto &self,Range r)->void {
            auto part=take(restrict_piece(p,r,w));
            auto f=dot(endpoint(part,false),axis),g=dot(endpoint(part,true),axis);
            if (!hull(f,g).contains(target)) return;
            if (r.depth<46 && r.b-r.a>0x1p-42) {
                for (auto h:take(bisect(r,w))) self(self,h);
            } else {
                answer=hull(answer,cross(axis,part.bounds.box));
            }
        };
        for (auto r:z.parts) sample(sample,r);
        if (!answer.finite()) reject("missing height");
        return answer;
    }

    void check(size_t index,std::span<Link const *const> links) {
        id=index;
        auto &z=s.contacts.stretches[id];
        auto &g=z.gap;
        x=g.domain;
        auto u=vector_box(g.axis);
        auto n=take(norm(u));
        axis={take(divide(u.x,n)),take(divide(u.y,n))};
        bool reverse=z.map->b.from>z.map->b.to;
        bool fan=g.decision==Gap::Decision::Fan;
        size_t roots=z.contact==Contact::Touch || fan || g.decision==Gap::Decision::OneRoot?1:z.contact==Contact::TwoRoots?2:0;
        if (links.size()!=roots) reject("wrong root count");
        trace(a,roots?links[0]->a:before(z.map->a),false);
        trace(b,roots?links[0]->b:before(z.map->b),reverse);
        for (auto v:a.vertices) seen[v]=id;
        // Both graphs cover X. Strict embedding rules out every other
        // intersection except at common vertices. Shared primitives also
        // have common endpoints; check them at the declared roots below.
        size_t common=0;
        for (auto v:b.vertices) if (seen[v]==id) {
            if (common==roots || v!=s.v.vertex[links[common]->a]) reject("extra common vertex");
            ++common;
        }
        if (common!=roots) reject("lost contact");
        if (!roots) {
            if (!((height(b)-height(a))*Interval(g.side)).positive()) reject("distinct side");
            return;
        }
        for (size_t i=0;i<roots;++i) {
            auto l=links[i];
            auto px=projection(s.v.vertex[l->a]);
            if (px.lo<=x.lo || px.hi>=x.hi ||
                (i && projection(s.v.vertex[links[0]->a]).hi>=px.lo)) reject("root order");
            for (bool back:{false,true}) {
                // At a single crossing the graph order swaps across
                // the root, cancelling the reverse viewing direction.
                if (!viewed(back)) continue;
                int side=fan || g.decision==Gap::Decision::OneRoot?g.side:g.side*((roots==1?back:i==0)?-1:1);
                local(strand(l->a,back),strand(l->b,back!=reverse),side,back);
            }
        }
    }
};
}

void orders(Scene const &s,Work &w)
{
    auto &e=s.v.events;
    if (e.conditional.empty() && !s.cover.radial_pairs) return;
    Replay r(s,w);
    if (s.cover.radial_pairs) {
        auto used=storage<unsigned char>(s.cover.centres.size(),w);
        for (auto &edge:s.b.edges) for (size_t j=edge.begin;j<edge.end;++j) {
            poll(w);
            auto &m=s.b.members[j];
            auto id=e.cuts[m.first].at.segment;
            for (size_t h:{2*id,2*id+1}) if (s.cover.centres[h]!=absent) {
                auto &v=s.p.segments[id].controls;
                auto d=v[1-h%2]-v[h%2];
                auto k=&edge-s.b.edges.data();
                for (size_t i=s.e.begin[k];i<s.e.begin[k+1];++i) {
                    step<Cost::Interval>(w);
                    auto &z=r.p.segments[i];
                    auto u=z.controls[z.degree]-z.controls[0];
                    if (m.source.reversed!=bool(h%2)) u={-u.x,-u.y};
                    if (!z.line_image() || !((abs(cross(u,d))*Interval(16384)).hi<dot(u,d).lo))
                        fail(Status::Unsupported,"shared ray order");
                    used[h]=1;
                }
            }
        }
        for (size_t i=0;i<used.size();++i)
            if (s.cover.centres[i]!=absent && !used[i]) fail(Status::Unsupported,"collapsed shared ray");
    }
    size_t next=0;
    for (size_t i:e.conditional) {
        poll(w);
        Link const *roots[2]{};
        size_t n=0;
        while (next<e.links.size()) {
            auto &l=e.links[next];
            if (l.kind==LinkKind::R || l.kind==LinkKind::T) {
                if (l.evidence!=i) break;
                if (n==2) fail(Status::InvalidInput,"excess contact roots");
                roots[n++]=&l;
            }
            ++next;
        }
        r.check(i,{roots,n});
    }
}
}
