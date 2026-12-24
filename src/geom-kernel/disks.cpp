// SPDX-License-Identifier: GPL-2.0-or-later
#include "disk-detail.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>

namespace Proof::GK::Detail {
[[noreturn]] void disk_failure(Disk const &d,char const *what)
{
    throw Failure{Status::Unsupported,std::format("{} at page ({}, {}), radius {}",what,d.centre[0],d.centre[1],d.radius)};
}

namespace {
using I=Interval;
struct Leaf { IPoint box; size_t id; };
using Tree=std::vector<DiskNode>;

size_t build(Tree &tree,std::span<Leaf> leaves,Work &w)
{
    poll(w);
    auto id=tree.size();
    auto box=leaves.front().box;
    tree.push_back({box,leaves.front().id,leaves.front().id});
    if (leaves.size()==1) return id;
    for (auto &leaf:leaves) { poll(w); box=combined(box,leaf.box); }
    auto dim=box.x.width()>=box.y.width()?0:1;
    auto mid=leaves.size()/2;
    std::nth_element(leaves.begin(),leaves.begin()+mid,leaves.end(),[&](auto &a,auto &b) {
        poll(w);
        auto x=centre(a.box)[dim],y=centre(b.box)[dim];
        return x<y || (x==y && a.id<b.id);
    });
    auto l=build(tree,leaves.first(mid),w),r=build(tree,leaves.subspan(mid),w);
    tree[id]={box,l,r};
    return id;
}
template<class F> void query(Tree const &tree,size_t i,Disk const &d,F const &f,Work &w)
{
    step<Cost::Candidate>(w);
    auto &node=tree[i];
    if (box_gap(node.box,vector_box(d.centre))>d.radius) return;
    if (node.left==node.right) return f(node.left);
    query(tree,node.left,d,f,w);
    query(tree,node.right,d,f,w);
}

IPoint part_bounds(Segment const &s)
{
    auto box=s.controls[0];
    for (unsigned i=1;i<=s.degree;++i) box=combined(box,s.controls[i]);
    if (auto &a=s.arc) {
        auto sc=take(det_sincos(hull(a->theta_a,a->theta_b)));
        box=combined(box,a->c+a->u*sc.cos+a->v*sc.sin);
    }
    return box;
}

// The full source hull can be much larger than a return. Prove every
// closed subrange outside, including the point on the exterior bracket.
void outside(Pieces const &p,Range range,Disk const &d,double stop,Work &w)
{
    auto &s=p.segments[range.segment];
    if (!s.arc || abs((s.arc->theta_b-s.arc->theta_a)*(I(range.b)-I(range.a))).hi<2) {
        auto b=take(restrict_piece(p,range,w)).bounds;
        auto o=vector_box(d.centre);
        if (box_gap(b.box,o)>d.radius) return;
        // A separating plane through the nearest side often proves a
        // diagonal collar or tangent without further subdivision.
        for (auto j:{0u,b.count-1}) {
            auto q=b.controls[j]-o;
            if (take(norm(q)).hi<=d.radius) disk_failure(d,"D1 return or nonincident point");
            auto axis=vector_box(centre(q));
            auto bound=(take(norm(axis))*I(d.radius)).hi;
            bool clear=true;
            for (auto h:b.points()) clear &= dot(h-o,axis).lo>bound;
            if (clear) return;
        }
        if (b.radius<=stop) disk_failure(d,"D1 return unresolved");
    }
    auto halves=bisect(range,w);
    if (!halves && halves.status==Status::NumericalFailure) disk_failure(d,"D1 stalled");
    for (auto half:take(std::move(halves))) outside(p,half,d,stop,w);
}

bool narrow(Directions const &cone,Point &axis)
{
    axis={0,0};
    for (unsigned i=0;i<cone.count;++i) {
        auto v=cone.generators[i];
        double length=take(norm(v)).hi;
        if (!length) return false;
        axis+=centre(v)/length;
    }
    auto d=vector_box(axis);
    auto scale=I(.75)*norm_sq(d);
    for (unsigned i=0;i<cone.count;++i) {
        auto v=cone.generators[i];
        auto proj=dot(v,d);
        if (!proj.positive() || square(proj).lo<(norm_sq(v)*scale).hi) return false;
    }
    return cone.count!=0;
}

// For any [a,b] measured from this end, the chord to a point
// equals the parameter distance times an average outward derivative.
// Intersect with the direct enclosure. This avoids subtracting two
// page-size numbers to recover a separation many orders smaller.
IPoint relative(Prefix const &h,double a,double b,IPoint direct)
{
    I t(std::min(a,b),std::max(a,b));
    if (h.id%2) t=I(1)-t;
    auto box=h.first*t;
    IPoint result{intersection(box.x,direct.x),intersection(box.y,direct.y)};
    if (!result.x.finite() || !result.y.finite()) fail(Status::NumericalFailure,"D2 relative displacement");
    return result;
}

bool bracket(Pieces const &p,Disk const &d,Strand &s,Prefix &h,Work &w)
{
    auto i=h.id/2;
    auto &g=p.segments[i];
    bool rev=h.id%2;
    auto o=vector_box(d.centre);
    // The speed only proposes the two parameters. Require a positive
    // collar at each end. For a retracted handle find them by bisection.
    auto speed=take(norm(g.first[rev?g.degree-1:0])).hi;
    if (auto &a=g.arc) {
        auto sc=take(det_sincos(rev?a->theta_b:a->theta_a));
        speed=take(norm((a->v*sc.cos-a->u*sc.sin)*(a->theta_b-a->theta_a))).hi;
    }
    auto propose=[&](double multiple) {
        double f=speed>0?std::min(.499,multiple*d.radius/speed):.25;
        return rev?1-f:f;
    };
    auto get=[&](bool inner) {
        auto t=propose(inner?.68:1.6);
        double a=rev?1:0,b=.5;
        for (unsigned j=0;j<64 && t!=a && t!=b;++j) {
            auto delta=take(evaluate(p,i,t,w))-o;
            auto r=take(norm(delta));
            if (inner && r.hi<d.radius && r.lo>.35*d.radius) { s.inside=t; h.collar=delta; return true; }
            if (!inner && r.lo>d.radius && r.hi<2*d.radius) { s.outside=t; return true; }
            if (r.hi<(inner?.65:1.55)*d.radius) a=t;
            else b=t;
            t=std::midpoint(a,b);
        }
        return false;
    };
    if (!get(true) || !get(false) || (rev?s.inside<=s.outside:s.inside>=s.outside)) return false;
    auto prefix=take(restrict_piece(p,{i,rev?s.outside:0,rev?1:s.outside},w));
    h.cone=prefix.directions;
    h.first=prefix.first;
    h.curvature=prefix.curvature_numerator;
    if (rev) {
        auto negate=[](IPoint v){return IPoint{-v.x,-v.y};};
        h.first=negate(h.first);
        h.curvature=-h.curvature;
        std::reverse(h.cone.generators.begin(),h.cone.generators.begin()+h.cone.count);
        for (unsigned k=0;k<h.cone.count;++k) h.cone.generators[k]=negate(h.cone.generators[k]);
    }
    if (!narrow(h.cone,s.axis)) disk_failure(d,"D2 prefix cone");
    h.tangent=h.cone.generators[0]; // S2 separately requires positive endpoint speed
    // The endpoint hull need not enclose the curve. Use the actual hull.
    h.collar=relative(h,s.inside,s.inside,h.collar);
    auto box=take(restrict_piece(p,{i,std::min(s.inside,s.outside),std::max(s.inside,s.outside)},w)).bounds.box;
    h.exit=relative(h,s.inside,s.outside,box-o);
    return true;
}

bool exits(Pieces const &p,Disk const &d,Disks &out,std::span<Prefix> row,Work &w)
{
    // Refine overlapping exit boxes *within* the original collars. Keep
    // the original t- for the exterior. A stalled comparison requests
    // another radius, never an inferred separation.
    for (size_t i=0;i<row.size();++i) for (size_t j=0;j<i;++j) {
        step<Cost::Pair>(w);
        // Leave enough room for strict subdivision at the inner ends
        // too. This is only a search heuristic, never a separation exit.
        auto a0=row[i].collar,b0=row[j].collar;
        if (!dot(a0,b0).negative()) {
            auto x=cross(a0,b0);
            if (abs(x).lo<=8*x.width()) return false;
        }
        if (box_gap(row[i].exit,row[j].exit)>0) continue;
        for (auto k:{i,j}) {
            auto &h=row[k];
            auto &s=out.strands[h.id];
            double a=s.inside,b=s.outside;
            for (unsigned n=0;n<48;++n) {
                double mid=std::midpoint(a,b);
                if (mid==a || mid==b) break;
                auto delta=take(evaluate(p,h.id/2,mid,w))-vector_box(d.centre);
                auto r=take(norm(relative(h,mid,mid,delta)));
                if (r.hi<d.radius) a=mid;
                else if (r.lo>d.radius) b=mid;
                else break;
                if (n%4==3) {
                    auto box=take(restrict_piece(p,{h.id/2,std::min(a,b),std::max(a,b)},w)).bounds.box;
                    box=relative(h,a,b,box-vector_box(d.centre));
                    // Preserve every separation already made with h.
                    h.exit={intersection(h.exit.x,box.x),intersection(h.exit.y,box.y)};
                    if (box_gap(row[i].exit,row[j].exit)>0) break;
                }
            }
            if (box_gap(row[i].exit,row[j].exit)>0) break;
        }
        if (!(box_gap(row[i].exit,row[j].exit)>0)) return false;
    }
    return true;
}

void certify(StrictMap &map,Emission const &e,size_t id,std::vector<Prefix> &row,double stop,Work &w,StrictFaults *bad)
{
    auto &out=map.disks;
    auto &d=out.nodes[id];
    auto &p=map.exterior;
    d.radius=p.eps/64;
    // Search heuristic only. At a nearly tangent arc pair, displacements
    // along the normal grow quadratically. Very small trial collars cannot
    // usually distinguish this from absolute coordinate roundoff. Use an
    // inexpensive additional interval screen on one such pair first.
    struct Trial {
        IPoint a,b;
        I rate;
        double speed;
        IPoint collar(double radius) const {
            I z=rate*I(.68*radius/speed);
            I t=square(z);
            // |cos z - 1| <= z^2/2, |sin z - z| <= |z|^3/6.
            double e=up(t.hi*.5),f=up((t*abs(z)).hi/6);
            return a*I(-e,e)+b*(z+I(-f,f));
        }
    } trial[8];
    size_t count=0,x=0,y=0;
    if (d.last-d.first>=3 && d.last-d.first<=8) {
        for (size_t j=d.first;j<d.last && x==y;++j) {
            auto h=out.rotation[j];
            auto &a=p.segments[h/2].arc;
            if (!a || !a->circular) continue;
            auto sc=take(det_sincos(h%2?a->theta_b:a->theta_a));
            auto t=(a->v*sc.cos-a->u*sc.sin);
            I rate=h%2?a->theta_a-a->theta_b:a->theta_b-a->theta_a;
            double speed=take(norm(t*rate)).hi;
            if (speed<=1) continue;
            trial[count]={a->u*sc.cos+a->v*sc.sin,t,rate,speed};
            for (size_t i=0;i<count;++i) {
                auto r=trial[i].b*trial[i].rate,s=t*rate;
                if (abs(cross(r,s)).hi<1e-10*trial[i].speed*speed && dot(r,s).positive()) {
                    x=i; y=count;
                    break;
                }
            }
            ++count;
        }
    }
    unsigned more=0;
    bool retry_rotation=false;
    for (unsigned n=0;;++n,d.radius*=2) {
        if (x!=y && !retry_rotation && n<15) {
            step<Cost::Pair>(w);
            auto r=trial[x].collar(d.radius),s=trial[y].collar(d.radius);
            if (cross(r,s).contains(0)) continue;
        }
        row.clear();
        bool ok=true;
        for (size_t j=d.first;j<d.last;++j) {
            auto k=out.rotation[j];
            append(row,Prefix{k,{},{},{},{},{},{},{}},w);
            if (!bracket(p,d,out.strands[k],row.back(),w)) { ok=false; break; }
        }
        auto separated=ok && exits(p,d,out,row,w);
        if (!separated) {
            if (retry_rotation || n>=40) disk_failure(d,ok?"D2 exit boxes":"D2 bracket");
            continue;
        }
        // D1 is independent of the rotation. Clip only the prefixes
        // actually belonging to this disk, including both ends of a loop.
        if (!out.parts.empty()) query(out.parts,0,d,[&](size_t i) {
            auto &a=out.strands[2*i],&b=out.strands[2*i+1];
            Range r{i,a.vertex==id?a.outside:0,b.vertex==id?b.outside:1};
            if (r.a>=r.b) {
                if (!bad) disk_failure(d,"D2 overlapping prefixes");
                bad->parts[i]=bad->vertices[id]=1;
                return;
            }
            // Incidence was checked on these exact stored bits. D2
            // already proved the outside endpoint beyond the disk.
            // On a straight ray its distance increases strictly all
            // the way to the other end. No second restriction needed.
            auto &part=p.segments[i];
            if ((a.vertex==id || b.vertex==id) && !part.arc && part.degree==1) return;
            try {
                outside(p,r,d,stop,w);
            } catch (Failure &f) {
                if (f.status==Status::Unsupported || f.status==Status::NumericalFailure) {
                    // This part violates D1. The D2 collars are
                    // independent, so finish every other part query
                    // and retain the full set of intruders for delta.
                    if (bad) {
                        bad->parts[i]=bad->vertices[id]=1;
                        return;
                    }
                    w.site.part=i;
                    f.detail+=std::format(" in D1 part {}, range [{}, {}]",i,r.a,r.b);
                }
                throw;
            }
        },w);
        auto saved=out.proofs.size();
        try {
            for (auto &h:row) {
                poll(w);
                if (!h.exit.x.finite() || !h.exit.y.finite()) disk_failure(d,"D2 inconsistent exit");
            }
            rotate(out,d,row,e,w);
            return;
        } catch (Failure const &f) {
            if (f.status!=Status::Unsupported || more++>=3) {
                if (!bad || (f.status!=Status::Unsupported && f.status!=Status::NumericalFailure)) throw;
                // D1 and D2 passed. The collar is still usable to find
                // other faults, but this map cannot be published.
                bad->vertices[id]=1;
                out.proofs.resize(saved);
                return;
            }
            retry_rotation=true;
            out.proofs.resize(saved);
        }
    }
}
}

void certify_disks(StrictMap &map,Emission const &e,Work &w,StrictFaults *bad)
{
    auto &out=map.disks;
    auto &p=map.exterior;
    auto n=p.segments.size(),m=out.nodes.size();
    take(w.reserve(std::max(n,m),sizeof(Leaf)));
    take(w.reserve(2*(n+m),sizeof(DiskNode)));
    std::vector<Leaf> leaves;
    leaves.reserve(std::max(n,m));
    out.parts.reserve(2*n);
    out.neighbours.reserve(2*m);
    for (size_t i=0;i<n;++i) {
        step<Cost::Interval>(w);
        leaves.push_back({part_bounds(p.segments[i]),i});
    }
    if (n) build(out.parts,leaves,w);
    leaves.clear();
    auto stop=take(numeric_floor(p.magnitude))/512;
    std::vector<Prefix> row;
    for (size_t k=0;k<m;++k) {
        auto i=bad && bad->backwards?m-1-k:k;
        auto &d=out.nodes[i];
        w.site={};
        try {
            certify(map,e,i,row,stop,w,bad);
        } catch (Failure &f) {
            w.site.vertex=i;
            if (f.status==Status::Unsupported || f.status==Status::NumericalFailure) {
                if (bad) {
                    bad->vertices[i]=2; // no usable collar
                    if (w.site.part<n) bad->parts[w.site.part]=1;
                    continue;
                }
                if (f.detail.find("at page")==std::string::npos)
                    f.detail+=std::format(" during disk proof at page ({}, {}), radius {}",
                                          d.centre[0],d.centre[1],d.radius);
                f.detail+=std::format(", vertex {}",i);
                for (size_t j=d.first;j<d.last && j-d.first<8;++j) {
                    auto strand=out.rotation[j];
                    auto &a=p.segments[strand/2].source;
                    f.detail+=std::format(", part {} {} (operand {}, path {}, command {}, range [{}, {}])",
                        strand/2,strand%2?"end":"start",a.operand,a.path,a.segment,a.t0,a.t1);
                }
                if (d.last-d.first>8) f.detail+=", ...";
            }
            throw;
        }
        I padding(-d.radius,d.radius);
        auto c=vector_box(d.centre);
        leaves.push_back({{c.x+padding,c.y+padding},i});
    }
    if (leaves.empty()) return;
    build(out.neighbours,leaves,w);
    for (size_t i=0;i<m;++i) {
        auto &d=out.nodes[i];
        if (bad && bad->vertices[i]==2) continue;
        query(out.neighbours,0,d,[&](size_t j) {
            if (j<=i) return;
            auto &q=out.nodes[j];
            if (!(take(norm(vector_box(q.centre)-vector_box(d.centre))).lo>up(d.radius+q.radius))) {
                w.site.vertex=i; w.site.neighbour=j;
                if (!bad) disk_failure(d,"D5 closed disks meet");
                bad->vertices[i]=bad->vertices[j]=1;
            }
        },w);
    }
}
} // namespace Proof::GK::Detail
