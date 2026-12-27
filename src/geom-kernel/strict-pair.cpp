// SPDX-License-Identifier: GPL-2.0-or-later
#include "strict-pair.h"
#include "disk-detail.h"
#include "pair-detail.h"
#include "checked.h"
#include <bit>
#include <limits>

namespace Proof::GK {
namespace {
using namespace Detail;
// Lower bound for projection from an exact common end, over the
// ENTIRE remaining range. For an arc the chord is 2 sin(z/2) times
// the oriented unit-angle derivative at the half-angle. For 0<z<3
// the factor is >= z/2, and that derivative is a positive sine
// interpolation of the two extremes, weights summing to at least 1.
double outward(Segment const &g,Range r,bool rev,IPoint at,IPoint axis,double reach)
{
    using I=Interval;
    if (auto &a=g.arc) {
        auto base=rev?a->theta_b:a->theta_a;
        auto rate=(rev?a->theta_a:a->theta_b)-base;
        if (rate.contains(0) || abs(rate).hi>=3) return 0;
        auto bound=[&](double t) {
            auto sc=take(det_sincos((base+take(angle_at(*a,t)))*I(.5)));
            auto y=dot(a->v*sc.cos-a->u*sc.sin,axis);
            return rate.positive()?y:-y;
        };
        auto z=min(bound(r.a),bound(r.b));
        return z.positive()?(I(reach)*abs(rate)*I(.5)*z).lo:0;
    }
    // Factor t from the projected Bernstein polynomial. Bound a
    // possibly negative leading term by n*min(0,h1). For a cubic
    // the rest is t*(3*(1-t)*h2+t*h3), with t >= reach.
    auto h=[&](unsigned i){return dot(g.controls[rev?g.degree-i:i]-at,axis);};
    if (g.line_image()) {
        auto z=h(g.degree);
        return std::min(0.,z.lo);
    }
    auto z=g.degree==2?h(2):min(I(3)*h(2),h(3));
    if (!z.positive()) return 0;
    I t(reach);
    return (t*(I(g.degree)*min(I(0),h(1))+t*z)).lo;
}

Point tangent(Segment const &s,bool rev)
{
    if (auto &e=s.arc) {
        auto sc=take(det_sincos(rev?e->theta_b:e->theta_a));
        auto v=centre(e->v*sc.cos-e->u*sc.sin);
        return (e->theta_b.lo>e->theta_a.hi)!=rev?v:-v;
    }
    auto v=centre(s.first[rev?s.degree-1:0]);
    return rev?-v:v;
}

// A strict projection gap relative to an exact anchor. On a prefix
// with outward derivative interval V, every displacement projects as
// distance-in-parameter times an average of d.V. This bound stays
// sharp when coordinates rounded outwards about the page origin overlap.
double local_gap(Pieces const &p,Range a,Range b,Work &w)
{
    auto &s=p.segments[a.segment],&t=p.segments[b.segment];
    for (bool x:{false,true}) for (bool y:{false,true}) {
        if (a.segment==b.segment && x==y) continue;
        auto o=s.controls[x?s.degree:0],q=t.controls[y?t.degree:0];
        if (o.x.lo!=o.x.hi || o.y.lo!=o.y.hi || q.x.lo!=q.x.hi || q.y.lo!=q.y.hi ||
            o.x.lo!=q.x.lo || o.y.lo!=q.y.lo) continue;
        auto reach=[](Range r,bool rev){return rev?down(1-r.b):r.a;};
        auto l=reach(a,x),r=reach(b,y);
        if (l<=0 || r<=0) continue;
        // One member may contribute a nonpositive, certified hull bound.
        if (s.arc || t.arc || s.degree>1 || t.degree>1) {
            step<Cost::Interval>(w);
            auto dir=t.line_image()?centre(t.controls[t.degree]-t.controls[0]):
                     s.line_image()?centre(s.controls[s.degree]-s.controls[0]):tangent(s,x);
            for (double sign:{1.,-1.}) {
                auto d=vector_box(Point(-dir[1],dir[0])*sign);
                auto bound=[&](Segment const &v,Range z,bool reverse,IPoint axis,double start) {
                    auto h=outward(v,z,reverse,o,axis,start);
                    if (h>0 || v.line_image()) return h;
                    if (v.arc) return -std::numeric_limits<double>::infinity();
                    // Zero from outward() can mean unknown. Recompute
                    // a signed hull bound, including for a split straight cubic.
                    h=0;
                    for (unsigned i=0;i<=v.degree;++i)
                        h=std::min(h,dot(v.controls[i]-o,axis).lo);
                    return h;
                };
                auto h=bound(s,a,x,d,l);
                auto k=bound(t,b,y,{-d.x,-d.y},r);
                if (!(Interval(h)+Interval(k)).positive()) continue;
                auto length=take(norm(d));
                if (length.positive())
                    return take(divide(Interval(h)+Interval(k),length)).lo;
            }
        }
        auto derivative=[&](Segment const &g,Range z,bool rev)->std::optional<IPoint> {
            Range prefix{z.segment,rev?z.a:0,rev?1:z.b};
            if (g.arc && (abs(g.arc->theta_b-g.arc->theta_a)*Interval(up(prefix.b-prefix.a))).hi>=2)
                return {};
            auto v=take(restrict_piece(p,prefix,w)).first;
            return rev?IPoint{-v.x,-v.y}:v;
        };
        auto u=derivative(s,a,x),v=derivative(t,b,y);
        if (!u || !v) continue;
        auto m=take(norm(*u)),n=take(norm(*v));
        if (!m.positive() || !n.positive()) continue;
        auto sum=centre(*u)/m.hi+centre(*v)/n.hi;
        auto d=vector_box(Point(-sum[1],sum[0]));
        auto z=dot(d,*u),h=dot(d,*v);
        if (z.negative()) { z=-z; h=-h; }
        if (z.positive() && h.negative()) {
            auto length=take(norm(d));
            if (length.positive())
                return take(divide(Interval(l)*Interval(z.lo)-Interval(r)*Interval(h.hi),length)).lo;
        }
    }
    return 0;
}
bool joint_bits(Pieces const &p,Range a,Range b)
{
    if (a.segment==b.segment && a.b==b.a)
        return std::bit_cast<uint64_t>(a.b)==std::bit_cast<uint64_t>(b.a);
    auto &s=p.segments[a.segment];
    auto x=s.controls[s.degree],y=p.segments[b.segment].controls[0];
    // A cross-segment declaration comes only from a source join
    // already checked bitwise. Require identical endpoint enclosures too.
    auto same=[](Interval u,Interval v) {
        return std::bit_cast<uint64_t>(u.lo)==std::bit_cast<uint64_t>(v.lo) &&
               std::bit_cast<uint64_t>(u.hi)==std::bit_cast<uint64_t>(v.hi);
    };
    return same(x.x,y.x) && same(x.y,y.y);
}
bool separate(Pieces const &p,Piece const &a,Piece const &b,Terminal &r,Work &w)
{
    if (r.distances.lo>0) return true;
    if (auto through=declared(p,a.range,b.range)) {
        auto same=*through?joint_bits(p,a.range,b.range):joint_bits(p,b.range,a.range);
        if (auto d=common_axis(a,b,false,Projection::Strict); same && d) {
            r.witness=Joint{*through,*d};
            return true;
        }
    }
    auto gap=local_gap(p,a.range,b.range,w);
    if (gap<=0) return false;
    r.distances.lo=gap;
    return true;
}
}

static Result<StrictCover> pairs(Pieces const &p,Work &w,bool compact,std::span<unsigned char> rejected,
                                 std::span<Strand const> exits)
{
    return checked([&] {
        if (!rejected.empty() && rejected.size()!=p.segments.size()) fail(Status::InvalidInput,"pair mask size");
        StrictCover result{take(strict_index(p,w)),{}};
        // 8 times 2^-52 M2 = floor/512. No user epsilon enters a strict test.
        tile(p,result.index,result.leaves,take(numeric_floor(p.magnitude))/512,
             separate,w,nullptr,false,compact?&result.separated:nullptr,rejected,exits);
        for (auto b:rejected) if (b) fail(Status::Unsupported,"failed strict pairs");
        return result;
    });
}
Result<StrictCover> strict_pairs(Pieces const &p,Work &w,bool compact)
{
    return pairs(p,w,compact,{},{});
}

Result<StrictCover> Detail::strict_exterior(StrictMap const &m,Work &w,std::span<unsigned char> rejected)
{
    // Diagnosis can continue after a failed disk. Never borrow those exits.
    if (!rejected.empty()) return pairs(m.exterior,w,true,rejected,{});
    return pairs(m.exterior,w,true,{},m.disks.strands);
}
} // namespace Proof::GK
