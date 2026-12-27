// SPDX-License-Identifier: GPL-2.0-or-later
#include "extract-detail.h"
#include "event-detail.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Proof::GK::Detail {
namespace {
using I=Interval;
using Chain=std::span<size_t const>;
Point start(Arrangement const &a,size_t h) { return a.nodes[a.t.sides[h].origin].position; }
Member const &member(Arrangement const &a,size_t h)
{
    return a.bundles.members[a.bundles.edges[a.e.parts[h/2].edge].begin];
}
bool line(Arrangement const &a,size_t h)
{
    return !a.e.parts[h/2].geometry.command.controls.index();
}
bool join(Selection const &q,size_t h,size_t j)
{
    auto &a=q.a;
    if (q.degree[a.t.sides[j].origin]!=2 || q.part[h]!=q.part[j] || q.part[h^1]!=q.part[j^1]) return false;
    if (line(a,h) && line(a,j)) {
        auto a0=start(a,h),a1=start(a,j),a2=start(a,j^1);
        auto d=a2-a0;
        // Proposal only. Prove against the full chord below.
        return std::abs(Geom::cross(a1-a0,d))<=a.p.eps*Geom::L2(d)/4 && Geom::dot(a1-a0,a2-a1)>0;
    }
    if (line(a,h) || line(a,j) || h%2!=j%2) return false;
    if (h%2) std::swap(h,j);
    auto &x=member(a,h),&y=member(a,j);
    // A drop may separate two cuts with the same carrier. The stored
    // assignment of the shared span knot pays its displacement on both
    // sides, and the carried vertex retains the intervening source range.
    auto &v=a.vertices;
    auto place=[&](size_t i){return v.events.cuts[i].at;};
    if (place(x.last).segment!=place(y.first).segment) return false;
    if (x.last!=y.first) {
        auto &list=v.dropped;
        auto it=std::lower_bound(list.begin(),list.end(),place(x.last),
            [&](Drop const &d,Place p){return place(d.first)<p;});
        for (size_t i=x.last;i!=y.first;++it) {
            step<Cost::Candidate>(q.w);
            if (it==list.end() || it->first!=i) return false;
            i=it->last;
        }
    }
    return a.e.parts[h/2].progress.from==0 && a.e.parts[h/2].progress.to==1 &&
           a.e.parts[j/2].progress.from==0 && a.e.parts[j/2].progress.to==1;
}

void add(Output &o,Emitted z,Chain hs,std::span<double const> cuts,bool reverse,Work &w)
{
    size_t i=o.edges.size();
    take(w.charge(Cost::Edge));
    append(o.edges,z,w);
    append(o.ends,reverse?hs.back()^1:hs.front(),w);
    append(o.ends,reverse?hs.front():hs.back()^1,w);
    for (size_t j=0;j<hs.size();++j) {
        size_t h=hs[j],use=2*i+reverse;
        if (o.portions[h].use!=absent) fail(Status::NumericalFailure,"repeated splice");
        o.portions[h]={use,{cuts[j],cuts[j+1]}};
        o.portions[h^1]={use^1,{1-cuts[j+1],1-cuts[j]}};
    }
    o.splices+=hs.size()-1;
}

// Proposed cuts are dyadic multiples of 2^-52 so reversal is exact.
// The recorded affine correspondence pays even for this quantization.
double knot(double t) { return std::ldexp(std::round(std::ldexp(t,52)),-52); }

bool straight(Selection const &q,Output &o,Chain hs)
{
    auto &a=q.a;
    auto p=start(a,hs.front()),z=start(a,hs.back()^1);
    auto u=vector_box(p),d=vector_box(z)-u;
    auto len=norm_sq(d);
    if (!len.positive()) return false;
    auto cuts=storage<double>(hs.size()+1,q.w);
    cuts.back()=1;
    double error=0;
    bool same=true;
    for (size_t i=1;i<hs.size();++i) {
        step<Cost::Interval>(q.w);
        Point x=start(a,hs[i]);
        auto v=vector_box(x);
        auto f=take(divide(dot(v-u,d),len));
        double t=cuts[i]=knot(std::midpoint(f.lo,f.hi));
        // Order of true projections and order of stored knots both matter.
        if (!dot(v-vector_box(start(a,hs[i-1])),d).positive() || !(t>cuts[i-1] && t<1)) return false;
        error=std::max(error,distance(v,u+d*I(t)));
        same &= (p[0]==z[0] && p[0]==x[0]) || (p[1]==z[1] && p[1]==x[1]);
    }
    if (!dot(vector_box(z)-vector_box(start(a,hs.back())),d).positive() || !(error<=a.p.eps/8)) return false;
    // Affine interpolation of the two end errors bounds each full span.
    o.changed|=!same;
    o.error=std::max(o.error,error);
    add(o,{{p,{z}},absent,{0,1},{},false,{}},hs,cuts,false,q.w);
    return true;
}

double arc_bound(DecodedArc x,DecodedArc const &y,double t,double u)
{
    // Absolute phase at each span start and the entire remaining sweep.
    auto l=take(angle_at(x,t)),r=take(angle_at(x,u));
    auto f=take(det_sincos(l)),g=take(det_sincos(y.theta_a));
    auto s=x.v*f.cos-x.u*f.sin,b=y.v*g.cos-y.u*g.sin;
    auto d=r-l,e=y.theta_b-y.theta_a;
    if (!d.positive() && !d.negative()) return INFINITY;
    if (!e.positive() && !e.negative()) return INFINITY;
    if (d.positive()!=e.positive()) b=b*I(-1);
    auto da=take(norm((x.u*f.cos+x.v*f.sin)-(y.u*g.cos+y.v*g.sin)));
    auto phase=abs(abs(d)-abs(e))*(take(norm(y.u))+take(norm(y.v)));
    return (take(norm(x.c-y.c))+da+take(norm(s-b))+phase).hi;
}

Bounds cubic(Bounds v)
{
    if (v.count==3) {
        v.controls[3]=v.controls[2];
        auto t=take(divide(I(1),I(3)));
        v.controls[2]=(v.controls[1]*I(2)+v.controls[2])*t;
        v.controls[1]=(v.controls[1]*I(2)+v.controls[0])*t;
        v.count=4;
    }
    return v;
}

bool curve(Selection const &q,Output &o,Chain hs)
{
    auto &a=q.a;
    auto &w=q.w;
    bool rev=hs.front()%2;
    auto &x=member(a,rev?hs.back():hs.front()),&y=member(a,rev?hs.front():hs.back());
    auto u=a.vertices.events.cuts[x.first],v=a.vertices.events.cuts[y.last];
    if (u.at.segment!=v.at.segment || u.at.t>=v.at.t) return false;
    // A common original proposes the parent only. Recheck *against
    // the emitted pieces*, not against the original path.
    auto ref=x.source;
    ref.t1=y.source.t1;
    if (hs.size()==1) {
        // A short S contact can have dropped just the last ulp at a
        // command end. Only re-propose a whole original if the missing
        // ranges really collapsed into the corresponding end vertices.
        auto tail=[&](size_t h,double l,double r) {
            if (l==r) return true;
            for (auto &s:a.nodes[a.t.sides[h].origin].links) {
                poll(w);
                if (ref.operand==s.operand && ref.path==s.path && ref.segment==s.segment &&
                    s.t0==l && s.t1==r) return true;
            }
            return false;
        };
        auto h=hs[0]&~size_t(1);
        for (auto j:{h,h+1}) {
            auto &node=a.strict.disks.nodes[a.t.sides[j].origin];
            if (node.last-node.first!=2) return false;
        }
        if (ref.kind!=SourceKind::Original || (ref.t0==0 && ref.t1==1) ||
            !tail(h,0,ref.t0) || !tail(h+1,ref.t1,1)) return false;
        u.at.t=ref.t0=0; v.at.t=ref.t1=1;
        u.box=take(evaluate(a.p,u.at.segment,0,w));
        v.box=take(evaluate(a.p,v.at.segment,1,w));
    }
    take(w.reserve(2,sizeof(Occurrence)+sizeof(EventVertex)+sizeof(size_t)+sizeof(Member)+sizeof(BundleEdge)));
    Vertices vertices;
    vertices.events.cuts={u,v};
    vertices.vertex={0,1};
    auto p=start(a,hs.front()),z=start(a,hs.back()^1);
    if (rev) std::swap(p,z);
    vertices.nodes={{0,p,0,0},{1,z,0,0}};
    Bundles b;
    b.members={{0,1,ref}};
    b.edges={{0,1,0,0,0}};
    auto parent=take(emit(*a.input,a.p,vertices,b,w));
    if (parent.parts.size()!=1) return false;
    auto output=parent.parts.front();
    if (hs.size()==1 && !output.reused) return false;
    auto cuts=storage<double>(hs.size()+1,w);
    cuts.back()=1;
    double error=0;
    Pieces net;
    if (!output.arc) {
        Segment seg{};
        seg.controls[0]=vector_box(p);
        auto &controls=output.geometry.command.controls;
        if (auto c=std::get_if<Point>(&controls)) seg.controls[seg.degree++]=vector_box(*c);
        if (auto c=std::get_if<std::array<Point,2>>(&controls))
            for (auto h:*c) seg.controls[seg.degree++]=vector_box(h);
        seg.controls[seg.degree]=vector_box(z);
        for (unsigned i=0;i<seg.degree;++i) seg.first[i]=(seg.controls[i+1]-seg.controls[i])*I(seg.degree);
        append(net.segments,seg,w);
        net.eps=a.p.eps;
    }
    for (size_t i=0;i<hs.size();++i) {
        auto &m=member(a,hs[i]);
        double t=rev?1-cuts[i]:cuts[i];
        if (i+1<hs.size()) {
            double f=(a.vertices.events.cuts[rev?m.first:m.last].at.t-u.at.t)/(v.at.t-u.at.t);
            cuts[i+1]=knot(rev?1-f:f);
        }
        if (!(cuts[i]<cuts[i+1] && cuts[i+1]<=1)) return false;
        double j=rev?1-cuts[i+1]:cuts[i+1];
        if (rev) std::swap(t,j);
        if (output.arc) {
            auto &old=a.e.parts[hs[i]/2];
            if (!old.arc) return false;
            error=std::max(error,arc_bound(parent.arcs[*output.arc].svg,a.e.arcs[*old.arc].svg,t,j));
        } else {
            auto n=cubic(take(restrict_piece(net,{0,t,j},w)).bounds);
            auto r=cubic(take(restrict_piece(a.strict.exterior,{hs[i]/2,0,1},w)).bounds);
            if (n.count!=4 || r.count!=4) return false;
            for (unsigned l=0;l<4;++l) error=std::max(error,distance(n.controls[l],r.controls[l]));
        }
        if (!(error<=a.p.eps/8)) return false;
    }
    if (output.arc) {
        append(o.arcs,parent.arcs[*output.arc],w);
        output.arc=o.arcs.size()-1;
    }
    o.changed=true;
    o.error=std::max(o.error,error);
    add(o,output,hs,cuts,rev,w);
    return true;
}
}

Output simplify(Selection const &q,bool attempt,std::span<unsigned char const> blocked)
{
    auto &a=q.a;
    auto &w=q.w;
    Output o;
    o.portions=storage<Portion>(a.t.sides.size(),w);
    std::vector<size_t> chain;
    for (auto &r:q.rings) {
        auto &hs=r.walk;
        auto n=hs.size();
        size_t first=0;
        if (attempt) while (first<n && join(q,hs[(first+n-1)%n],hs[first])) { poll(w); ++first; }
        for (size_t i=0;i<n;) {
            poll(w);
            size_t h=hs[(first+i)%n];
            ++i;
            if (o.portions[h].use!=absent) continue;
            chain.clear();
            append(chain,h,w);
            while (attempt && i<n) {
                auto j=hs[(first+i)%n];
                if (o.portions[j].use!=absent || !join(q,chain.back(),j)) break;
                append(chain,j,w);
                ++i;
            }
            auto &part=a.e.parts[h/2];
            if ((blocked.empty() || !blocked[h/2]) && (chain.size()>1 || (attempt && !line(a,h) && !part.reused &&
                part.progress.from==0 && part.progress.to==1))) {
                try {
                    if (line(a,h)?straight(q,o,chain):curve(q,o,chain)) {
                        append(o.proposals,o.edges.size()-1,w);
                        continue;
                    }
                } catch (Failure const &f) {
                    if (f.status!=Status::Unsupported && f.status!=Status::NumericalFailure) throw;
                }
            }
            for (auto j:chain) {
                auto e=a.e.parts[j/2];
                if (e.arc) {
                    append(o.arcs,a.e.arcs[*e.arc],w);
                    e.arc=o.arcs.size()-1;
                }
                double cuts[]={0,1};
                add(o,e,{&j,1},cuts,j%2,w);
            }
        }
    }
    return o;
}
}
