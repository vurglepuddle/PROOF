// SPDX-License-Identifier: GPL-2.0-or-later
#include "pair-detail.h"
#include "disks.h"
#include "checked.h"
#include <algorithm>
#include <format>
#include <numeric>
#include <tuple>

namespace Proof::GK::Detail {
Point centre(IPoint p) { return {std::midpoint(p.x.lo,p.x.hi),std::midpoint(p.y.lo,p.y.hi)}; }
IPoint vector_box(Point d) { return {Interval(d[0]),Interval(d[1])}; }
IPoint endpoint(Piece const &p,bool end) { return p.bounds.controls[end?p.bounds.count-1:0]; }
static Point chord(Piece const &p) { return centre(endpoint(p,true))-centre(endpoint(p,false)); }

std::optional<Point> common_axis(Piece const &a,Piece const &b,bool reverse,Projection kind)
{
    if (a.point || b.point) return {};
    auto works=[&](Point d) {
        return projects(a.directions,d,kind) && projects(b.directions,reverse?-d:d,kind);
    };
    auto u=chord(a), v=chord(b);
    if (reverse) v=-v;
    for (auto d:{u,v,u+v}) if (works(d)) return d;
    auto x=find_axis(a.directions,kind),y=find_axis(b.directions,kind);
    if (!x || !y) return {};
    if (reverse) *y=-*y;
    for (auto d:{*x,*y,*x+*y}) if (works(d)) return d;
    return {};
}

std::optional<bool> declared(Pieces const &p,Range a,Range b)
{
    auto consecutive=[&](Range x,Range y) {
        return (x.segment==y.segment && x.b==y.a) ||
               (x.b==1 && y.a==0 && p.segments[x.segment].next==y.segment);
    };
    if (consecutive(a,b)) return true;
    if (consecutive(b,a)) return false;
    return {};
}

// Finite specialization of the same bounds for two line hulls. Source
// coordinates and their convex restrictions are <= 2^20 in magnitude.
// Scale each interval by a singleton, round each product before adding.
// This avoids building checked Result objects per control and projection.
static Interval lines(Bounds const &a,Bounds const &b,std::span<Point const> axes)
{
    auto upper=[](double x,double y) {
        return up(std::sqrt(up(up(x*x)+up(y*y))));
    };
    auto project=[](Bounds const &v,Point d) {
        auto lo=[](Interval x,double t) { return down((t<0?x.hi:x.lo)*t); };
        auto hi=[](Interval x,double t) { return up((t<0?x.lo:x.hi)*t); };
        auto x=v.controls[0],y=v.controls[1];
        return Interval(down(std::min(lo(x.x,d[0])+lo(x.y,d[1]),lo(y.x,d[0])+lo(y.y,d[1]))),
                        up(std::max(hi(x.x,d[0])+hi(x.y,d[1]),hi(y.x,d[0])+hi(y.y,d[1]))));
    };
    double l=box_gap(a.box,b.box);
    for (auto d:axes) {
        auto x=project(a,d),y=project(b,d);
        double g=std::max(down(x.lo-y.hi),down(y.lo-x.hi));
        if (g>0) l=std::max(l,down(g/upper(d[0],d[1])));
    }
    double h=0;
    for (unsigned i=0;i<2;++i) for (unsigned j=0;j<2;++j) {
        auto p=a.controls[i],q=b.controls[j];
        auto far=[](Interval x,Interval y) { return up(std::max(x.hi-y.lo,y.hi-x.lo)); };
        h=std::max(h,upper(far(p.x,q.x),far(p.y,q.y)));
        if (!i && !j) {
            auto near=[](Interval x,Interval y) {
                double z=std::max(0.,down(std::max(x.lo-y.hi,y.lo-x.hi)));
                return std::max(0.,down(z*z));
            };
            double sq=down(near(p.x,q.x)+near(p.y,q.y));
            if (sq>0) l=std::max(l,down(down(down(std::sqrt(sq))-a.radius)-b.radius));
        }
    }
    if (!(l<=h) || !std::isfinite(h)) fail(Status::NumericalFailure,"line distances");
    return Interval(l,h);
}

Interval distances(Piece const &a,Piece const &b)
{
    // The two chord normals can separate long thin hulls with overlapping boxes.
    std::array<Point,2> axes;
    unsigned n=0;
    for (auto d:{chord(a),chord(b)}) {
        if (std::max(std::abs(d[0]),std::abs(d[1]))>0x1p-480)
            axes[n++]={-d[1],d[0]};
    }
    if (a.bounds.count==2 && b.bounds.count==2)
        return lines(a.bounds,b.bounds,{axes.data(),n});
    return take(distance_bounds(a.bounds,b.bounds,{axes.data(),n}));
}

// For a line one new point, evaluated on the original net, gives both child
// boxes. These are exactly the boxes bound_controls would get. The derivative
// generator is constant in the source parameter. Delay the radius until needed.
static Piece part(Pieces const &p,Range r,Work &w)
{
    if (r.segment<p.initial.size()) {
        auto const &v=p.initial[r.segment];
        auto z=v.range;
        if (r.segment==z.segment && r.a==z.a && r.b==z.b && r.depth==z.depth) return v;
    }
    return take(restrict_piece(p,r,w));
}

// Only the strict map supplies exits, from the same immutable bits
// and the same collars. For unit rays u,v meeting a disk of radius r,
// D2 gives gap g <= r |u-v|. Every kept point on either straight ray
// has radius > r/4 (the inner bracket even exceeds .35 r). Hence
// |xu-yv|^2 = (x-y)^2 + xy |u-v|^2 >= g^2/16. This is strict Apart,
// never a Joint between primitives. Any movement rebuilds D2 first.
static bool separated_rays(Pieces const &p,PendingPair root,std::span<Strand const> exits)
{
    size_t i=root.first.segment,j=root.second.segment;
    if (i==j || p.segments[i].degree!=1 || p.segments[i].arc ||
        p.segments[j].degree!=1 || p.segments[j].arc) return false;
    for (auto a:{2*i,2*i+1}) for (auto b:{2*j,2*j+1}) {
        if (exits[a].vertex!=exits[b].vertex) continue;
        return down(box_gap(exits[a].exit,exits[b].exit)*.25)>0;
    }
    return false;
}

void tile(Pieces const &p,PairPlan const &plan,std::vector<Terminal> &out,double stop,LeafTest test,Work &w,
          Cover *cover,bool replay,size_t *strict_separated,std::span<unsigned char> rejected,std::span<Strand const> exits)
{
    struct Pending {
        Piece fixed;
        Range cut;
        bool first;
        IPoint mid,end;
        bool line;
    };
    std::vector<Pending> todo;
    // A pair-product tiling often splits the same side again on a
    // different branch. A cache hit has exactly the same immutable
    // source, interval and depth. Charge the logical restriction too.
    std::vector<Piece> cache;
    auto restriction=[&](Range r) {
        if (plan.pending.size()<64) return take(restrict_piece(p,r,w));
        if (cache.empty()) {
            take(w.reserve(512,sizeof(Piece)));
            cache.resize(512);
            for (auto &v:cache) v.range.segment=SIZE_MAX;
        }
        auto hash=std::bit_cast<uint64_t>(r.a)^std::rotl(std::bit_cast<uint64_t>(r.b),19)^r.segment;
        auto &v=cache[(hash*0x9e3779b97f4a7c15ULL)>>55];
        auto t=v.range;
        if (r.segment==t.segment && r.a==t.a && r.b==t.b && r.depth==t.depth) {
            step<Cost::Interval>(w);
            take(w.depth(r.depth));
        } else v=take(restrict_piece(p,r,w));
        return v;
    };
    auto remaining=plan.pending.size();
    bool compact=cover && !replay;
    for (auto root:plan.pending) {
        if (!cover) { w.site.part=root.first.segment; w.site.other=root.second.segment; }
        --remaining;
        if (strict_separated && !exits.empty() && separated_rays(p,root,exits)) {
            step<Cost::Pair>(w);
            ++*strict_separated;
            continue;
        }
        // At an exact common point the complete oriented rays are
        // separated by more than twice the half angle of the cones
        // independently checked by orders(). This is neither a Cross
        // nor a proximity exit. The index retains each product.
        if (cover && !cover->centres.empty()) {
            auto separated=[&] {
                auto i=2*root.first.segment,j=2*root.second.segment;
                if (i==j) return false;
                for (size_t a:{i,i+1}) {
                    auto origin=cover->centres[a];
                    if (origin==SIZE_MAX) continue;
                    for (size_t b:{j,j+1}) if (origin==cover->centres[b]) {
                        auto ray=[&](size_t k) {
                            auto &v=p.segments[k/2].controls;
                            return v[1-k%2]-v[k%2];
                        };
                        auto u=ray(a),v=ray(b);
                        return (abs(cross(u,v))*Interval(4096)).lo>dot(u,v).hi;
                    }
                }
                return false;
            };
            if (separated()) {
                step<Cost::Pair>(w);
                ++cover->radial_pairs;
                continue;
            }
        }
        auto a=part(p,root.first,w),b=part(p,root.second,w);
        bool line=false;
        auto process=[&] {
            step<Cost::Pair>(w);
            if (line) {
                // The exact coordinate gap is >= downward-rounded subtraction
                // of outward bounds. It is already a term of distance_bounds.
                if (strict_separated && box_gap(a.bounds.box,b.bounds.box)>0) {
                    ++*strict_separated;
                    return;
                }
                if (compact && box_gap(a.bounds.box,b.bounds.box)>p.eps*.5) {
                    ++cover->apart;
                    return;
                }
                for (auto v:{&a,&b}) if (v->bounds.radius<0)
                    v->bounds.radius=take(norm(endpoint(*v,true)-endpoint(*v,false))).hi;
            }
            auto d=distances(a,b);
            if (strict_separated && d.lo>0) { ++*strict_separated; return; }
            if (compact && d.lo>p.eps*.5) {
                ++cover->apart;
                return;
            }
            PendingPair box{a.range,b.range};
            Terminal record{box,d,Apart{}};
            if (test(p,a,b,record,w)) {
                if (cover && std::holds_alternative<Apart>(record.witness)) {
                    ++cover->apart;
                    if (compact) return;
                }
                if (replay) append(cover->replay,Cover::Hulls{a.bounds,b.bounds},w);
                append(out,std::move(record),w);
                return;
            }
            double x=a.bounds.radius,y=b.bounds.radius;
            if (x<=stop && y<=stop && strict_separated) {
                auto q=centre(endpoint(a,false));
                throw Failure{Status::NumericalFailure,std::format(
                    "strict exterior unresolved at page ({}, {}), part {} [{}, {}], part {} [{}, {}], gap [{}, {}]",
                    q[0],q[1],a.range.segment,a.range.a,a.range.b,b.range.segment,b.range.a,b.range.b,d.lo,d.hi)};
            }
            if (x<=stop && y<=stop) fail(Status::NumericalFailure,"unresolved pair at stopping radius");
            bool first=x>y || (x==y && std::tie(box.first.segment,box.first.a)<
                                        std::tie(box.second.segment,box.second.a));
            auto &v=first?a:b;
            auto halves=take(bisect(v.range,w));
            take(w.queue(remaining+todo.size()+2));
            auto const &s=p.segments[v.range.segment];
            line=!s.arc && s.degree==1 && !s.point;
            IPoint mid{};
            if (line) {
                step<Cost::Interval>(w);
                mid=line_value(s,halves[0].b);
            }
            append(todo,Pending{first?b:a,halves[1],first,mid,endpoint(v,true),line},w);
            if (line) {
                v.range=halves[0];
                v.bounds.controls[1]=mid;
                v.bounds.box=combined(v.bounds.controls[0],mid);
                v.bounds.radius=-1;
            } else v=restriction(halves[0]);
            return;
        };
        for (;;) {
            auto n=todo.size();
            try {
                process();
            } catch (Failure const &f) {
                if (rejected.empty() || (f.status!=Status::Unsupported && f.status!=Status::NumericalFailure))
                    throw;
                // Further subdivisions of this root implicate the same
                // two primitives. Visit all other roots independently.
                rejected[root.first.segment]=rejected[root.second.segment]=1;
                todo.clear();
                break;
            }
            if (todo.size()>n) continue;
            if (todo.empty()) break;
            auto &z=todo.back();
            (z.first?b:a)=z.fixed;
            auto &v=z.first?a:b;
            line=z.line;
            if (line) {
                // Reuse only source derivative data. Either side may have
                // descended in the meantime, always on its original segment.
                v.range=z.cut;
                v.bounds.controls[0]=z.mid;
                v.bounds.controls[1]=z.end;
                v.bounds.box=combined(z.mid,z.end);
                v.bounds.radius=-1;
            } else v=restriction(z.cut);
            todo.pop_back();
        }
    }
    poll(w);
}
} // namespace Proof::GK::Detail
