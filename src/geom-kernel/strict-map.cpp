// SPDX-License-Identifier: GPL-2.0-or-later
#include "disk-detail.h"
#include <bit>
#include <cmath>

namespace Proof::GK {
namespace {
using namespace Detail;

bool identical(Point a,Point b)
{
    for (int i:{0,1}) if (std::bit_cast<uint64_t>(a[i])!=std::bit_cast<uint64_t>(b[i])) return false;
    return true;
}

Segment source(Emission const &e,Emitted const &part,SourceRef ref)
{
    Segment s;
    s.source=ref;
    auto const &g=part.geometry;
    s.controls[0]=vector_box(g.start);
    if (auto q=std::get_if<Point>(&g.command.controls)) s.controls[s.degree++]=vector_box(*q);
    if (auto q=std::get_if<std::array<Point,2>>(&g.command.controls))
        for (auto h:*q) s.controls[s.degree++]=vector_box(h);
    s.controls[s.degree]=vector_box(g.command.end);
    if (std::holds_alternative<ArcTo>(g.command.controls)!=part.arc.has_value())
        fail(Status::InvalidInput,"strict arc readback");
    if (part.arc) {
        if (*part.arc>=e.arcs.size()) fail(Status::InvalidInput,"strict arc index");
        s.arc=e.arcs[*part.arc].svg;
    } else {
        s.point=true;
        for (unsigned j=0;j<s.degree;++j) {
            auto a=s.controls[j],b=s.controls[j+1];
            if (a.x.lo==b.x.lo && a.y.lo==b.y.lo) continue;
            s.first[j]=(b-a)*Interval(s.degree);
            s.point=false;
        }
    }
    return s;
}

void incidence(StrictMap &out,Emission const &e,Vertices const &v,Bundles const &b,Work &w,StrictFaults *bad)
{
    auto &p=out.exterior;
    auto &d=out.disks;
    auto n=e.parts.size();
    if (e.begin.size()!=b.edges.size()+1 || e.begin.front() || e.begin.back()!=n || n<b.edges.size())
        fail(Status::InvalidInput,"strict edge range");
    size_t count=v.nodes.size()+(n-b.edges.size());
    if (bad) {
        take(w.reserve(count+n,sizeof(unsigned char)));
        bad->vertices.assign(count,0);
        bad->parts.assign(n,0);
    }
    take(w.reserve(count,sizeof(Disk)));
    take(w.reserve(n,sizeof(Segment)+2*(sizeof(Strand)+sizeof(size_t))));
    d.nodes.reserve(count);
    d.strands.reserve(2*n);
    d.rotation.resize(2*n);
    p.segments.reserve(n);
    for (auto &node:v.nodes) { poll(w); d.nodes.push_back({node.position}); }
    auto vertex=[&](size_t i) {
        if (i>=v.vertex.size() || v.vertex[i]>=v.nodes.size()) fail(Status::InvalidInput,"strict vertex");
        return v.vertex[i];
    };
    for (size_t edge=0;edge<b.edges.size();++edge) {
        auto m=b.edges[edge].begin;
        if (m>=b.members.size() || e.begin[edge]>=e.begin[edge+1] || e.begin[edge+1]>n)
            fail(Status::InvalidInput,"strict part range");
        auto &member=b.members[m];
        auto a=vertex(member.first);
        for (size_t i=e.begin[edge];i<e.begin[edge+1];++i) {
            poll(w);
            w.site.part=i;
            auto &part=e.parts[i];
            auto z=vertex(member.last);
            // Promote every interior join. Never grant a Joint merely
            // because the two pieces belong to one source edge.
            if (i+1<e.begin[edge+1]) {
                z=d.nodes.size();
                d.nodes.push_back({part.geometry.command.end});
            }
            if (part.edge!=edge) fail(Status::InvalidInput,"strict edge ID");
            if (!identical(d.nodes[a].centre,part.geometry.start)) disk_failure(d.nodes[a],"incidence start bits");
            if (!identical(d.nodes[z].centre,part.geometry.command.end)) disk_failure(d.nodes[z],"incidence end bits");
            p.segments.push_back(source(e,part,member.source));
            if (p.segments.back().point) {
                w.site.constant=true;
                if (!bad) disk_failure(d.nodes[a],"D2 constant part");
                bad->parts[i]=1;
            }
            for (auto id:{a,z}) {
                d.strands.push_back({id,0,0,{},{},{}});
                ++d.nodes[id].last;
            }
            a=z;
        }
    }
    size_t total=0;
    for (auto &disk:d.nodes) {
        poll(w);
        disk.first=total;
        total+=disk.last;
        disk.last=disk.first;
    }
    for (size_t i=0;i<d.strands.size();++i) {
        poll(w);
        d.rotation[d.nodes[d.strands[i].vertex].last++]=i;
    }
}
}

Result<StrictMap> strict_map(Emission const &e,Vertices const &v,Bundles const &b,double eps,Work &w,StrictFaults *bad)
{
    return checked([&] {
        take(numeric_environment());
        poll(w);
        w.site={};
        StrictMap result;
        auto &p=result.exterior;
        if (!std::isfinite(eps) || eps<take(numeric_floor(e.magnitude)))
            fail(Status::InvalidInput,"strict epsilon");
        p.eps=eps;
        p.magnitude=e.magnitude;
        incidence(result,e,v,b,w,bad);
        if (w.site.constant) fail(Status::Unsupported,"constant parts");
        w.site={};
        certify_disks(result,e,w,bad);
        take(w.reserve(p.segments.size(),sizeof(Piece)));
        p.initial.reserve(p.segments.size());
        for (size_t i=0;i<p.segments.size();++i) {
            w.site.part=i;
            auto &s=result.disks.strands[2*i],&t=result.disks.strands[2*i+1];
            if (bad && (bad->vertices[s.vertex]==2 || bad->vertices[t.vertex]==2)) continue;
            if (!(s.outside<t.outside)) {
                if (!bad) disk_failure(result.disks.nodes[s.vertex],"D2 overlapping prefixes");
                bad->parts[i]=1;
                continue;
            }
            Range r{i,s.inside,t.inside};
            auto &arc=p.segments[i].arc;
            if (arc && abs(arc->theta_b-arc->theta_a).hi>=2) {
                for (auto half:take(bisect(r,w))) append(p.initial,take(restrict_piece(p,half,w)),w);
            } else append(p.initial,take(restrict_piece(p,r,w)),w);
        }
        // Only adjacent restrictions of the very same continuous
        // primitive can now use a Joint. Segment::next is always empty.
        w.site={};
        result.proof=take(strict_exterior(result,w,bad?std::span(bad->parts):std::span<unsigned char>{}));
        if (bad) for (auto x:bad->vertices) if (x) fail(Status::Unsupported,"failed disks");
        w.site={};
        return result;
    });
}
} // namespace Proof::GK
