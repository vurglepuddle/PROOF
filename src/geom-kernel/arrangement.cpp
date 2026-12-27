// SPDX-License-Identifier: GPL-2.0-or-later
#include "map-detail.h"

namespace Proof::GK {
using namespace Detail;

Result<Topology> label(Scene const &s,Diagnostics &d,Work &w)
{
    return checked([&] {
        take(w.poll());
        Topology t;
        d.stage="orders";
        orders(s,w);
        d.stage="walks";
        walks(s,t,w);
        Rays rays(s,t,w);
        d.stage="nesting";
        nest(t,rays);
        d.stage="winding";
        wind(s,t,w);
        validate(s,t,rays,d,w);
        take(w.poll());
        return t;
    });
}

Result<Topology> certify(InputSet const &in,Pieces const &p,Cover const &cover,Contacts const &contacts,
                         Vertices &v,Bundles &b,Emission &e,StrictMap &map,Diagnostics &d,Work &w)
{
    auto attempt=[&]{ return label({in,p,cover,contacts,v,b,e,map},d,w); };
    auto t=attempt();
    if (t || d.stage!="orders" || t.status!=Status::Unsupported || v.events.conditional.empty()) return t;
    ++d.retries;
    d.predicate=t.detail;
    return checked([&] {
        d.stage="revoked vertices";
        v=take(vertices(p,cover,contacts,w,{true,v.events.conditional}));
        if (!v.events.conditional.empty()) fail(Status::NumericalFailure,"incomplete revocation");
        d.stage="revoked bundles";
        b=take(bundles(in,p,contacts,v,w));
        d.stage="revoked emission";
        e=take(emit(in,p,v,b,w));
        d.stage="revoked strict map";
        map=take(strict_map(e,v,b,p.eps,w));
        return take(attempt());
    });
}

namespace {
// A promotion can change cuts throughout a bundle family and move
// incident ends at a common vertex. Do not connect an entire drawing
// just because two commands were consecutive on a closed path.
bool depends(Pieces const &p,Cover const &cover,Contacts const &c,Vertices const &v,
             Bundles const &b,Emission const &e,std::span<size_t const> ids,Work &w)
{
    auto hit=w.site;
    if (ids.empty()) return false;
    if (hit.order) return true;
    if (hit.source==absent && hit.part==absent && hit.vertex==absent) return false;
    auto parent=storage<size_t>(p.segments.size(),w);
    for (size_t i=0;i<parent.size();++i) parent[i]=i;
    auto root=[&](size_t x) {
        while (x!=parent[x]) x=parent[x]=parent[parent[x]];
        return x;
    };
    for (auto &s:c.stretches) {
        poll(w);
        parent[root(s.map->a.segment)]=root(s.map->b.segment);
    }
    auto affected=storage<unsigned char>(parent.size(),w);
    for (auto id:ids) affected[root(c.stretches[id].map->a.segment)]=1;
    auto touches=[&](size_t i){ return i<parent.size() && affected[root(i)]; };
    if (touches(hit.source)) return true;
    if (v.vertex.empty()) {
        // A failed closure has not yet published its vertex table.
        for (auto i:cover.index.pending) {
            poll(w);
            if ((i.first.segment==hit.source && touches(i.second.segment)) ||
                (i.second.segment==hit.source && touches(i.first.segment))) return true;
        }
        return false;
    }
    auto marked=storage<unsigned char>(v.nodes.size(),w);
    for (size_t i=0;i<v.vertex.size();++i)
        if (touches(v.events.cuts[i].at.segment)) marked[v.vertex[i]]=1;
    auto at=[&](size_t i){ return i<marked.size() && marked[i]; };
    if (at(hit.vertex) || at(hit.neighbour)) return true;
    size_t joint=v.nodes.size();
    for (size_t i=0;i<b.edges.size();++i) {
        poll(w);
        auto &edge=b.edges[i];
        auto &m=b.members[edge.begin];
        auto l=v.vertex[m.first],r=v.vertex[m.last];
        auto n=e.begin.empty()?0:e.begin[i+1]-e.begin[i];
        auto incident=[&](size_t j){return j==l || j==r || (n>1 && j>=joint && j-joint<n-1);};
        auto part=[&](size_t j){return n && j>=e.begin[i] && j<e.begin[i+1];};
        if (at(l) || at(r)) {
            if (incident(hit.vertex) || incident(hit.neighbour) || part(hit.part) || part(hit.other)) return true;
            for (size_t j=edge.begin;j<edge.end;++j)
                if (v.events.cuts[b.members[j].first].at.segment==hit.source) return true;
        }
        if (n) joint+=n-1;
    }
    return false;
}
}

Result<Topology> construct(InputSet const &in,Pieces const &p,Cover const &cover,Contacts const &c,
                           Vertices &v,Bundles &b,Emission &e,StrictMap &map,Diagnostics &d,Work &w)
{
    return checked([&] {
        std::vector<size_t> revoke;
        for (;;) {
            w.site={};
            auto stage=[&](char const *name) {
                d.stage=revoke.empty()?name:std::string("revoked ")+name;
            };
            try {
                stage("vertices"); v=take(vertices(p,cover,c,w,{true,revoke}));
                stage("bundles"); b=take(bundles(in,p,c,v,w));
                stage("emission"); e=take(emit(in,p,v,b,w,&c));
                stage("strict map"); map=take(strict_map(e,v,b,p.eps,w));
                w.site={};
                return take(certify(in,p,cover,c,v,b,e,map,d,w));
            } catch (Failure const &f) {
                if (!revoke.empty() || (f.status!=Status::Unsupported && f.status!=Status::NumericalFailure) ||
                    (d.stage!="vertices" && d.stage!="bundles" && d.stage!="emission" && d.stage!="strict map"))
                    throw;
                for (size_t i=0;i<c.stretches.size();++i) {
                    poll(w);
                    if (c.stretches[i].gap.decision!=Gap::Decision::Bundle) append(revoke,i,w);
                }
                if (!depends(p,cover,c,v,b,e,revoke,w)) throw;
                d.predicate=d.stage+": "+f.detail;
                ++d.retries;
            }
        }
    });
}

void Arrangement::expose(Work &w)
{
    auto &d=strict.disks;
    links=storage<std::vector<SourceRef>>(d.nodes.size(),w);
    auto count=storage<size_t>(links.size(),w);
    for (auto i:vertices.vertex) {poll(w); ++count[i];}
    for (auto &drop:vertices.dropped) {poll(w); ++count[vertices.vertex[drop.first]];}
    for (size_t i=0;i<count.size();++i) if (count[i]) {
        take(w.reserve(count[i],sizeof(SourceRef)));
        links[i].reserve(count[i]);
    }
    for (size_t i=0;i<vertices.vertex.size();++i) {
        poll(w);
        auto a=vertices.events.cuts[i].at;
        auto source=p.segments[a.segment].source;
        source.t0=source.t1=a.t;
        append(links[vertices.vertex[i]],source,w);
    }
    for (auto &drop:vertices.dropped) {
        auto a=vertices.events.cuts[drop.first].at,b=vertices.events.cuts[drop.last].at;
        auto source=p.segments[a.segment].source;
        source.t0=a.t; source.t1=b.t;
        append(links[vertices.vertex[drop.first]],source,w);
    }
    take(w.reserve(e.parts.size(),sizeof(Contour)+sizeof(Primitive)+sizeof(EdgeUse)+
                   8*sizeof(size_t)+2*sizeof(Node)+sizeof(Span)));
    edges.reserve(e.parts.size()); geometry.reserve(e.parts.size());
    for (size_t i=0;i<e.parts.size();++i) {
        poll(w);
        auto &part=e.parts[i];
        auto &edge=bundles.edges[part.edge];
        geometry.push_back(part.geometry);
        Contour &c=edges.emplace_back();
        c.kind=ContourKind::Open;
        c.edges.push_back({i,false});
        c.nodes={Node::Corner,Node::Corner};
        c.span_vertices={t.sides[2*i].origin,t.sides[2*i+1].origin};
        c.spans.push_back({0,1});
        c.span_begin.push_back(1);
        for (size_t j=edge.begin;j<edge.end;++j) {
            auto source=bundles.members[j].source;
            source.progress0=part.progress.from; source.progress1=part.progress.to;
            append(c.sources,source,w);
            if (part.progress.from!=0) {
                source.progress1=source.progress0;
                append(links[t.sides[2*i].origin],source,w);
            }
        }
        c.source_begin.push_back(c.sources.size());
    }
    for (size_t i=0;i<links.size();++i) {
        poll(w);
        auto q=d.nodes[i].centre;
        append(nodes,Vertex{q,vector_box(q),links[i]},w);
    }
    for (auto &cell:t.cells) append(faces,Face{cell.walks,cell.covering},w);
}

Map Detail::build(std::shared_ptr<InputSet const> in,Tolerances const &t,Diagnostics &d,Work &w)
{
    take(w.poll());
    if (!in) fail(Status::InvalidInput,"missing input snapshot");
    d.units_per_mm=in->units_per_mm; d.output_scale=in->output_scale;
    d.sigma=take(page_scale(*in));
    d.requested_eps=t.eps;
    take(w.reserve(1,sizeof(Arrangement)));
    auto a=std::make_shared<Arrangement>();
    a->input=in;
    d.stage="pieces";
    a->p=take(make_pieces(*in,t.eps?t.eps:0x1p-20,w));
    auto budget=take(admit(t,{a->p.magnitude,d.sigma}));
    if (a->p.eps!=budget.eps) {
        // Decode and bound again at the admitted floor.
        a->p=take(make_pieces(*in,budget.eps,w));
    }
    d.used_eps=budget.eps;
    d.stage="cover";
    a->cover=take(pair_cover(a->p,w));
    d.stage="contacts";
    a->contacts=take(contacts(a->p,a->cover,w));
    take(source_seams(*in,a->p,a->contacts,w));
    auto make=[&]{return construct(*in,a->p,a->cover,a->contacts,a->vertices,a->bundles,a->e,a->strict,d,w);};
    auto topology=make();
    bool revoked=d.stage.starts_with("revoked ");
    auto disable=[&] {
        for (auto &s:a->contacts.stretches) {
            poll(w);
            if (s.opposed) continue;
            s.gap={};
            s.contact=Contact::Bundle;
        }
    };
    if (revoked && !topology) disable();
    if (topology.status==Status::Unsupported &&
        (d.stage.ends_with("vertices") || d.stage.ends_with("strict map") ||
         d.stage.ends_with("emission") || d.stage.ends_with("bundles")) &&
        take(regroup(a->p,a->cover,a->contacts,w))) {
        if (revoked) disable();
        ++d.repartitions;
        d.predicate=d.stage+": "+topology.detail;
        a->vertices={}; a->bundles={}; a->e={}; a->strict={};
        topology=make();
    }
    // A cut of the product grid can put both ends of a surviving
    // sliver in one class. Try one different partition, from scratch,
    // before denying the command. Split at 3/8 (halving repeats
    // the original bisections). For a collapsed short arc replace
    // the angle hints, which can be arbitrarily close to an anchor
    // after decimal input. Never remove a source command boundary.
    if (topology.status==Status::Unsupported && w.site.constant) {
        revoked |= d.stage.starts_with("revoked ");
        ++d.repartitions;
        d.predicate=d.stage+": "+topology.detail;
        a->vertices={}; a->bundles={}; a->e={}; a->strict={};
        auto &p=a->p;
        auto old=std::move(p.initial);
        p.initial.clear();
        bool arc_retry=d.stage.ends_with("emission");
        for (auto &piece:old) {
            poll(w);
            auto r=piece.range;
            auto &arc=p.segments[r.segment].arc;
            if (arc_retry && arc && abs(arc->theta_b-arc->theta_a).hi<2) {
                if (r.a!=0) continue;
                r.b=1;
            }
            double t=std::lerp(r.a,r.b,.375);
            if (piece.point || !(r.a<t && t<r.b)) append(p.initial,piece,w);
            else {
                take(w.depth(r.depth+1));
                append(p.initial,take(restrict_piece(p,{r.segment,r.a,t,r.depth+1},w)),w);
                append(p.initial,take(restrict_piece(p,{r.segment,t,r.b,r.depth+1},w)),w);
            }
        }
        if (arc_retry) {
            // Neither direction nor separation transfers. Rebuild all
            // proofs below and recheck the numeric floor on the new hulls.
            for (auto &q:p.initial) {
                poll(w);
                auto box=q.bounds.box;
                p.magnitude=std::max({p.magnitude,abs(box.x).hi,abs(box.y).hi});
            }
            if (p.magnitude>0x1p20 || take(admit(t,{p.magnitude,d.sigma})).eps!=p.eps)
                fail(Status::Unsupported,"arc repartition exceeds coordinate budget");
        }
        d.stage="cover";
        a->cover=take(pair_cover(p,w));
        d.stage="contacts";
        a->contacts=take(contacts(p,a->cover,w));
        take(regroup(p,a->cover,a->contacts,w));
        if (revoked) disable();
        else take(source_seams(*in,p,a->contacts,w));
        topology=make();
    }
    if (!topology && topology.status==Status::Unsupported) {
        // Preserve the failing site's source key before this attempt dies.
        // The editor must not have to parse a translated diagnostic.
        auto &site=w.site;
        if (site.source<a->p.segments.size()) {
            append(d.involved,a->p.segments[site.source].source,w);
        } else if (site.vertex<a->vertices.nodes.size()) {
            auto k=a->vertices.nodes[site.vertex].representative;
            append(d.involved,a->p.segments[a->vertices.events.cuts[k].at.segment].source,w);
        } else if (site.part<a->e.parts.size()) {
            auto edge=a->e.parts[site.part].edge;
            append(d.involved,a->bundles.members[a->bundles.edges[edge].begin].source,w);
        }
    }
    a->t=take(std::move(topology));
    d.stage="view";
    a->expose(w);
    take(w.poll());
    d.stage="complete";
    take(w.reserve(d.collapses.size(),sizeof(Collapse)+sizeof(SourceRef)));
    take(w.reserve(d.unwitnessed_components.size(),sizeof(size_t)));
    a->evidence=d;
    return a;
}

Outcome<Map> build_arrangement(std::shared_ptr<InputSet const> in,Tolerances const &t,Limits l,CancelToken const &c)
{
    Work w(l,c);
    Diagnostics d;
    d.stage="admission";
    auto result=checked([&]{return build(in,t,d,w);});
    d.work=w.counts();
    if (!result) d.predicate=result.detail;
    return {std::move(result),std::move(d)};
}

Outcome<View> view(Map const &a,Work &w)
{
    Diagnostics d;
    d.stage="view"; d.work=w.counts();
    return {checked([&] {
        take(w.poll());
        if (!a) fail(Status::InvalidInput,"missing arrangement");
        return View{a,0,a->nodes,a->t.sides,a->faces,a->edges,a->geometry};
    }),std::move(d)};
}

Result<size_t> locate(Map const &a,Point q,Work &w)
{
    return checked([&] {
        take(numeric_environment());
        take(w.poll());
        if (!a || !std::isfinite(q[0]) || !std::isfinite(q[1])) fail(Status::InvalidInput,"point location");
        auto scene=a->scene();
        Rays rays(scene,a->t,w);
        auto f=rays.face(q);
        if (f==absent) fail(Status::Unsupported,"no certified point ray");
        return f;
    });
}
Result<std::span<int64_t const>> winding(Map const &a,size_t face)
{
    using R=Result<std::span<int64_t const>>;
    if (!a || face>=a->t.cells.size()) return R::failure(Status::InvalidInput,"missing face");
    size_t n=a->input->operands.size();
    return R::success(std::span<int64_t const>(a->t.winding).subspan(face*n,n));
}
}
