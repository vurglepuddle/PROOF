// SPDX-License-Identifier: GPL-2.0-or-later
#include "strict-pair.h"
#include "pair-detail.h"
#include "checked.h"
#include <bit>

namespace Proof::GK {
namespace {
using namespace Detail;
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

Result<StrictCover> strict_pairs(Pieces const &p,Work &w,bool compact)
{
    return checked([&] {
        StrictCover result{take(strict_index(p,w)),{}};
        // 8 times 2^-52 M2 = floor/512. No user epsilon enters a strict test.
        tile(p,result.index,result.leaves,take(numeric_floor(p.magnitude))/512,
             separate,w,nullptr,false,compact?&result.separated:nullptr);
        return result;
    });
}
} // namespace Proof::GK
