// SPDX-License-Identifier: GPL-2.0-or-later
#include "disk-detail.h"
#include "dd.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>

namespace Proof::GK::Detail {
namespace {
using I=Interval;
I direction(double x,double y)
{
    // Quarter-linear coordinates, monotone inside each quadrant.
    I den=I(std::abs(x))+I(std::abs(y));
    auto fraction=take(divide(I(std::abs(y)),den));
    if (x>=0) return y>=0?fraction:-fraction;
    return y>=0?I(2)-fraction:I(2)+fraction;
}
I sector(Prefix const &p,Disk const &disk)
{
    I hull_angle=I::empty();
    double origin=0;
    // Every generator box is in the certified D2 cone. Angle extrema
    // are at corners, and positive combinations stay in the sector.
    for (unsigned j=0;j<p.cone.count;++j) {
        auto g=p.cone.generators[j];
        for (auto x:{g.x.lo,g.x.hi}) for (auto y:{g.y.lo,g.y.hi}) {
            auto a=direction(x,y);
            if (hull_angle.is_empty()) origin=a.lo;
            if (a.lo<origin-2) a=a+I(4);
            if (a.lo>origin+2) a=a-I(4);
            hull_angle=hull(hull_angle,a);
        }
    }
    if (hull_angle.lo<0) hull_angle=hull_angle+I(4);
    if (!hull_angle.finite() || hull_angle.lo<0 || hull_angle.lo>=4 || hull_angle.width()>=1)
        disk_failure(disk,"D6 sector width");
    return hull_angle;
}

// Strict projection has already been proved on the prefix. An axial
// control polygon stays on that line even after splitting a cubic.
bool straight(Emission const &e,size_t id)
{
    auto &g=e.parts[id/2].geometry;
    auto h=std::get_if<std::array<Point,2>>(&g.command.controls);
    if (!h) return false;
    if ((*h)[0]==g.start && (*h)[1]==g.command.end) return true;
    for (int i:{0,1})
        if ((*h)[0][i]==g.start[i] && (*h)[1][i]==g.start[i] && g.command.end[i]==g.start[i]) return true;
    return false;
}

// A scaled exact direction suffices here. Use only exact binary differences.
// For an axis-aligned quarter ellipse, the normalized chord components
// are +/-1, so its midpoint plus a signed quarter turn of the half-chord
// is the exact centre. This proves horizontal/vertical tangency without
// subtracting two transcendental endpoint enclosures.
std::optional<Point> exact_ray(Emission const &e,size_t id)
{
    auto &g=e.parts[id/2].geometry;
    bool reverse=id%2;
    Point a=reverse?g.command.end:g.start,b=reverse?g.start:g.command.end;
    if (auto h=std::get_if<Point>(&g.command.controls)) b=*h;
    if (auto h=std::get_if<std::array<Point,2>>(&g.command.controls)) {
        // First nonzero Bernstein difference, including stationary ends.
        if ((*h)[reverse?1:0]!=a) b=(*h)[reverse?1:0];
        else if ((*h)[reverse?0:1]!=a) b=(*h)[reverse?0:1];
    }
    auto dx=take(two_sum(b[0],-a[0])),dy=take(two_sum(b[1],-a[1]));
    if (dx.lo || dy.lo) return {};
    if (auto r=std::get_if<ArcTo>(&g.command.controls)) {
        if (r->large_arc || (r->degrees!=0 && std::abs(r->rx)!=std::abs(r->ry)) ||
            std::abs(dx.hi)!=std::abs(r->rx) || std::abs(dy.hi)!=std::abs(r->ry)) return {};
        bool positive=(r->sweep!=reverse);
        return ((dx.hi>0)==(dy.hi>0))==positive?Point(dx.hi,0):Point(0,dy.hi);
    }
    if (!dx.hi && !dy.hi) return {};
    return Point(dx.hi,dy.hi);
}

int orientation(Emission const &e,Prefix const &b,Prefix const &a,Disk const &disk)
{
    auto x=cross(b.tangent,a.tangent);
    if (x.positive()) return 1;
    if (x.negative()) return -1;
    auto u=exact_ray(e,b.id),v=exact_ray(e,a.id);
    if (!u || !v) disk_failure(disk,"D6 S2 tangent sign");
    auto l=take(two_product((*u)[0],(*v)[1])),r=take(two_product((*u)[1],(*v)[0]));
    if (l.hi!=r.hi) return l.hi<r.hi?-1:1;
    return (l.lo>r.lo)-(l.lo<r.lo);
}

Point common(std::span<Prefix> p,Disk const &disk)
{
    auto works=[&](Point axis) {
        return std::all_of(p.begin(),p.end(),[&](auto &s){return projects(s.cone,axis,Projection::Strict);});
    };
    Point sum(0,0);
    auto unit=[](IPoint box){return centre(box)/take(norm(box)).hi;};
    for (auto &s:p) for (unsigned i=0;i<s.cone.count;++i) sum+=unit(s.cone.generators[i]);
    if (works(sum)) return sum;
    for (auto &a:p) for (auto &b:p)
        for (unsigned i=0;i<a.cone.count;++i) for (unsigned j=0;j<b.cone.count;++j) {
            auto d=unit(a.cone.generators[i])+unit(b.cone.generators[j]);
            if (works(d)) return d;
        }
    disk_failure(disk,"D6 cluster projection");
}
I second(Prefix const &p,Point d,Disk const &disk)
{
    auto speed=dot(vector_box(d),p.first);
    if (!speed.positive()) disk_failure(disk,"D6 S2 regularity");
    return take(divide(p.curvature,speed*square(speed)));
}
void cluster(Disks &out,Disk &disk,std::span<Prefix> p,Emission const &e,Work &w)
{
    if (p.size()>8) disk_failure(disk,"D6 cluster exceeds eight");
    if (p.size()==1) return;
    auto d=common(p,disk);
    unsigned rank[8]{};
    for (size_t i=0;i<p.size();++i) for (size_t j=i+1;j<p.size();++j) {
        step<Cost::Pair>(w);
        auto &b=p[i],&a=p[j];
        if (b.sector.hi<a.sector.lo) { ++rank[j]; continue; }
        int sign=orientation(e,b,a,disk);
        // A retracted straight cubic has stationary parameter ends but
        // its graph on the common strict projection is affine.
        auto first=straight(e,b.id)?I(0):second(b,d,disk);
        auto last=straight(e,a.id)?I(0):second(a,d,disk);
        if (sign>=0 && first.hi<last.lo) {
            ++rank[j];
            append(out.proofs,OrderProof{b.id,a.id,d,first,last,!sign},w);
        } else if (sign<=0 && last.hi<first.lo) {
            ++rank[i];
            append(out.proofs,OrderProof{a.id,b.id,d,last,first,!sign},w);
        } else disk_failure(disk,"D6 S2 curvature order");
    }
    // All pairs were decided. A tournament with distinct predecessor
    // counts is transitive (remove the unique zero and induct).
    std::array<Prefix,8> sorted{};
    bool seen[8]{};
    for (size_t i=0;i<p.size();++i) {
        if (seen[rank[i]]) disk_failure(disk,"D6 cyclic contradiction");
        seen[rank[i]]=true;
        sorted[rank[i]]=p[i];
    }
    std::copy_n(sorted.begin(),p.size(),p.begin());
}
}

void rotate(Disks &out,Disk &disk,std::span<Prefix> p,Emission const &e,Work &w)
{
    for (auto &x:p) {
        poll(w);
        out.strands[x.id].exit=x.exit;
        out.strands[x.id].quarter=x.sector=sector(x,disk);
    }
    std::sort(p.begin(),p.end(),[&](auto &a,auto &b){
        poll(w);
        return std::tie(a.sector.lo,a.id)<std::tie(b.sector.lo,b.id);
    });
    // Include the preceding turn in the running maximum. Cut only at
    // a strict gap, even when the last cluster straddles east.
    double high=-4;
    for (auto &x:p) high=std::max(high,up(x.sector.hi-4));
    size_t split=0;
    while (split<p.size() && high>=p[split].sector.lo) {
        high=std::max(high,p[split].sector.hi);
        ++split;
    }
    if (split && split==p.size()) disk_failure(disk,"D6 cluster wraps onto itself");
    for (size_t i=0;i<split;++i) p[i].sector=p[i].sector+I(4);
    std::rotate(p.begin(),p.begin()+split,p.end());
    // Recheck the wrap gap after outward rounding of the lifted turn.
    // The order by low must also survive that rounding.
    if (!p.empty()) {
        disk.cut=p.front().sector.lo;
        auto limit=down(disk.cut+4);
        double low=disk.cut;
        for (auto &s:p) {
            poll(w);
            if (s.sector.lo<low || s.sector.hi>=limit) disk_failure(disk,"D6 cyclic gap");
            low=s.sector.lo;
        }
    }
    disk.proof=out.proofs.size();
    for (size_t i=0;i<p.size();) {
        poll(w);
        size_t j=i+1;
        high=p[i].sector.hi;
        while (j<p.size() && p[j].sector.lo<=high) {
            high=std::max(high,p[j].sector.hi);
            ++j;
        }
        cluster(out,disk,p.subspan(i,j-i),e,w);
        i=j;
    }
    disk.stop=out.proofs.size();
    for (size_t i=0;i<p.size();++i) out.rotation[disk.first+i]=p[i].id;
}
} // namespace Proof::GK::Detail
