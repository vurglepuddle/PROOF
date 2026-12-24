// SPDX-License-Identifier: GPL-2.0-or-later
#include "face-detail.h"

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

class Arrangement {
public:
    std::shared_ptr<InputSet const> input;
    Pieces p;
    Cover cover;
    Contacts contacts;
    Vertices vertices;
    Bundles bundles;
    Emission e;
    StrictMap strict;
    Topology t;
    std::vector<Face> faces;
    std::vector<Vertex> nodes;
    std::vector<std::vector<SourceRef>> links;
    std::vector<Primitive> geometry;
    std::vector<Contour> edges;

    Scene scene() const {return {*input,p,cover,contacts,vertices,bundles,e,strict};}
    void expose(Work &w) {
        auto &d=strict.disks;
        links=storage<std::vector<SourceRef>>(d.nodes.size(),w);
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
                       6*sizeof(size_t)+2*sizeof(Node)+sizeof(Span)));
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
};

Outcome<Map> build_arrangement(std::shared_ptr<InputSet const> in,Tolerances const &t,Limits l,CancelToken const &c)
{
    Work w(l,c);
    Diagnostics d;
    d.stage="admission";
    auto result=checked([&]() -> Map {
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
        d.stage="vertices";
        a->vertices=take(vertices(a->p,a->cover,a->contacts,w));
        d.stage="bundles";
        a->bundles=take(bundles(*in,a->p,a->contacts,a->vertices,w));
        d.stage="emission";
        a->e=take(emit(*in,a->p,a->vertices,a->bundles,w,&a->contacts));
        d.stage="strict map";
        a->strict=take(strict_map(a->e,a->vertices,a->bundles,budget.eps,w));
        a->t=take(certify(*in,a->p,a->cover,a->contacts,a->vertices,a->bundles,a->e,a->strict,d,w));
        d.stage="view";
        a->expose(w);
        take(w.poll());
        d.stage="complete";
        return a;
    });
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
