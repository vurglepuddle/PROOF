// SPDX-License-Identifier: GPL-2.0-or-later
#include "det-math.h"
#include "det-math-coefficients.h"
#include <algorithm>
#include <cmath>
#include <array>

namespace Proof::GK {
namespace {
/* Error argument (round-to-nearest, gradual underflow, no contraction):
 * For |x| <= 16 choose integer n = round(x / pio2[0]). Subtract n times
 * each of three pio2 limbs separately in DD; do not round n*pi/2 first.
 * The sum of the limbs differs from pi/2 by < 2^-160. Its multiplication
 * by |n| <= 11 contributes < 11*2^-160. DD expansion compression records
 * the absolute sum of every discarded term, so cancellation loses no bound.
 * Refuse unless the resulting remainder enclosure is inside [-.786,.786].
 * Horner evaluates the degree-29 sine and degree-28 cosine Taylor polynomials
 * in bounded DD. Coefficients enclose the exact signed rational 1/k!: the
 * stored radius covers hi+lo rounding (decimal generation used 130 digits).
 * The bounded fast path below has its own arithmetic bound.
 * Taylor remainders on this range are bounded by |r|*.786^30/31! and
 * .786^30/30!, respectively; both are below |r|*2^-116 and 2^-116.
 * Polynomial evaluation propagates the reduction radius as input uncertainty.
 * Final conversion encloses hi+lo and the accumulated radius, then intersects
 * with [-1,1]. These are enclosures, not estimates based on libc sin/cos.
 * A final width check refuses a scalar enclosure wider than four ulp at its
 * largest endpoint. Thus successful results have a checked small width too.
 * For |x| <= 2^-27, |sin(x)-x| <= |x|^3/6 is less than one predecessor
 * spacing (also in the subnormal binade); 0 <= 1-cos(x) <= x*x/2 < 2^-55.
 * The direct one-sided enclosures avoid squaring subnormal inputs in DD.
 */
using detail::pio2;

// Horner on |r| <= .786. Use the ordinary DD reduction and expansion
// below as a fallback. For this bounded polynomial a fixed absolute
// charge suffices. A and B are normalized pairs. Their high parts are
// <= 2 in modulus and their lows <= 2^-51. FMA recovers the leading
// product residual. Omitting low*low costs <= 2^-102. Each of the six
// rounded small products/sums below has magnitude < 2^-46 and hence
// absolute error <= 2^-99 (also covers subnormal rounding). TwoSum
// itself is exact. Thus a stage costs < 2^-95 including the coefficient
// radius (< 2^-100). Squaring r costs the same. The exact Horner tails
// have magnitude <= sum 1/(2j)! < 1.55. With |z| <= .62, each step
// transports <= .62 times the previous error plus < 3*2^-95 for z and
// the stage. Induction gives error < 2^-91, justifying the bounds on
// both high parts throughout. The final sine product scales the entire
// small calculation by |r| (each small term <= |r|*2^-46). We only
// use it for |r| >= 2^-58. Even 100 accumulated half-subnormal
// roundings cost < |r|*2^-1000 there. The absolute 2^-147
// reduction term costs at most 2^-89 relative to this cutoff.
Sum sum(double a,double b) {
    double h=a+b,t=h-a;
    return {h,(a-(h-t))+(b-t)};
}
Sum step(Sum a,Sum b,DD c={}) {
    double h=a.hi*b.hi;
    double l=(std::fma(a.hi,b.hi,-h)+a.hi*b.lo)+a.lo*b.hi;
    auto s=sum(h,c.hi);
    return sum(s.hi,(s.lo+c.lo)+l);
}
Sum horner(Sum z,DD const *c) {
    Sum v{c[14].hi,c[14].lo};
    for (int j=13;j>=0;--j) v=step(v,z,c[j]);
    return v;
}
std::optional<SinCos> quick(double x,int n) {
    // n != 0 implies |x| >= .78. x and n*pio2[0] are multiples
    // of 2^-53. The remainder is below one, so FMA gives it exactly.
    double h=std::fma(-double(n),pio2[0],x);
    if (std::abs(h)>.7859) return {};
    double l=-n*pio2[1];
    auto d=sum(h,l);
    double tail=std::fma(-double(n),pio2[1],-l)-n*pio2[2];
    auto r=sum(d.hi,d.lo+tail);
    double a=std::abs(r.hi);
    if (a<0x1p-58) return {};
    // The tail has magnitude < 2^-102. Forming it and adding it
    // to d.lo costs < 2^-147 + a*2^-102, including the pi tail.
    // Use 2^-84 relative for sine and absolute for cosine, covering
    // reduction by the unit derivative bound plus the Taylor remainder.
    auto z=step(r,r);
    auto s=step(horner(z,detail::sine),r),c=horner(z,detail::cosine);
    auto box=[](Sum y,double err) {
        return intersection(enclosure({y.hi,y.lo,err}),Interval(-1,1));
    };
    auto si=box(s,a*0x1p-84),co=box(c,0x1p-84);
    for (auto v:{si,co}) {
        auto m=std::max(std::abs(v.lo),std::abs(v.hi));
        if (!v.finite() || v.width()>4*(up(m)-m)) return {};
    }
    switch ((n%4+4)%4) {
        case 0: return SinCos{si,co};
        case 1: return SinCos{co,-si};
        case 2: return SinCos{-si,-co};
        default: return SinCos{-co,si};
    }
}
Result<DD> polynomial(DD z, DD const *c) {
    DD p=c[14];
    for (int j=13;j>=0;--j) {
        auto m=dd_multiply(p,z);
        if (!m) return m;
        auto a=dd_add(*m.value,c[j]);
        if (!a) return a;
        p=*a.value;
    }
    return Result<DD>::success(p);
}
Result<Interval> atan_scalar(double y, double x) {
    auto pi=pi_interval();
    if (y==0) return Result<Interval>::success(x<0?pi:Interval(0));
    if (x==0) return Result<Interval>::success(y<0?-pi*Interval(.5):pi*Interval(.5));
    double ax=std::abs(x),ay=std::abs(y);
    auto z=divide(Interval(std::min(ax,ay)),Interval(std::max(ax,ay)));
    if (!z) return z;
    auto root=sqrt(Interval(1)+square(*z.value));
    if (!root) return root;
    auto q=divide(*z.value,Interval(1)+*root.value);
    if (!q) return q;
    if (abs(*q.value).hi>.415) return Result<Interval>::failure(Status::NumericalFailure,"atan reduction");
    auto zz=square(*q.value);
    Interval p;
    for (int k=48;k>=0;--k) {
        auto c=divide(Interval(k%2?-1:1),Interval(2*k+1));
        if (!c) return c;
        p=*c.value+zz*p;
    }
    // atan z = 2 atan q. Alternating remainder <= 2*.415^99/99 < 2^-118.
    Interval a=Interval(2)*(*q.value)*p+Interval(-0x1p-118,0x1p-118);
    if (ay>ax) a=pi*Interval(.5)-a;
    if (x<0) a=pi-a;
    if (y<0) a=-a;
    return Result<Interval>::success(a);
}
}
Interval pi_interval() { return Interval(0x1.921fb54442d18p+1,up(0x1.921fb54442d18p+1)); }
static Result<SinCos> scalar(double x) {
    if (auto env=numeric_environment(); !env) return Result<SinCos>::failure(env.status,env.detail);
    if (!std::isfinite(x)) return Result<SinCos>::failure(Status::InvalidInput,"nonfinite angle");
    if (std::abs(x)>supported_angle) return Result<SinCos>::failure(Status::Unsupported,"angle exceeds 16 radians");
    if (x==0) return Result<SinCos>::success({Interval(x),Interval(1)});
    if (std::abs(x)<=0x1p-27)
        return Result<SinCos>::success({x>0?Interval(down(x),x):Interval(x,up(x)),Interval(down(1),1)});
    int n=static_cast<int>(std::round(x/pio2[0]));
    if (auto fast=quick(x,n)) return Result<SinCos>::success(*fast);
    DD r{x};
    for (double limb:pio2) {
        auto m=dd_multiply(DD{static_cast<double>(n)},DD{limb});
        if (!m) return Result<SinCos>::failure(m.status,m.detail);
        auto a=dd_add(r,negate(*m.value));
        if (!a) return Result<SinCos>::failure(a.status,a.detail);
        r=*a.value;
    }
    r.error=up(r.error+std::abs(n)*0x1p-160);
    if (abs(enclosure(r)).hi>.786) return Result<SinCos>::failure(Status::NumericalFailure,"sincos reduction");
    auto z=dd_multiply(r,r);
    if (!z) return Result<SinCos>::failure(z.status,z.detail);
    auto s=polynomial(*z.value,detail::sine),c=polynomial(*z.value,detail::cosine);
    if (!s || !c) return Result<SinCos>::failure(Status::NumericalFailure,"sincos polynomial");
    s=dd_multiply(r,*s.value);
    if (!s) return Result<SinCos>::failure(s.status,s.detail);
    s.value->error=up(s.value->error+abs(enclosure(r)).hi*0x1p-116);
    c.value->error=up(c.value->error+0x1p-116);
    Interval si=enclosure(*s.value),co=enclosure(*c.value);
    SinCos out;
    switch ((n%4+4)%4) {
        case 0: out={si,co}; break;
        case 1: out={co,-si}; break;
        case 2: out={-si,-co}; break;
        default: out={-co,si};
    }
    out.sin=intersection(out.sin,Interval(-1,1));
    out.cos=intersection(out.cos,Interval(-1,1));
    for (auto i:{out.sin,out.cos}) {
        double m=std::max(std::abs(i.lo),std::abs(i.hi));
        if (!i.finite() || i.width()>4*(up(m)-m))
            return Result<SinCos>::failure(Status::NumericalFailure,"sincos enclosure too wide");
    }
    return Result<SinCos>::success(out);
}
Result<SinCos> det_sincos(double x) {
    // Repeated restrictions, inversions and closures revisit the same binary
    // angles. Only memoize successful enclosures under the thread contract.
    struct Entry { uint64_t key; SinCos value; };
    static thread_local Entry cache[8192]{};
    auto key=std::bit_cast<uint64_t>(x);
    if (!key) return scalar(x);
    auto &entry=cache[((key^(key>>29))*0x9e3779b97f4a7c15ULL)>>51];
    if (entry.key==key) return Result<SinCos>::success(entry.value);
    auto r=scalar(x);
    if (r) entry={key,*r.value};
    return r;
}
Result<SinCos> det_sincos(Interval x) {
    if (!x.finite()) return Result<SinCos>::failure(Status::InvalidInput,"nonfinite angle interval");
    auto a=det_sincos(x.lo),b=det_sincos(x.hi);
    if (!a || !b) return Result<SinCos>::failure(Status::Unsupported,"angle exceeds supported range");
    SinCos r{hull(a.value->sin,b.value->sin),hull(a.value->cos,b.value->cos)};
    // Same outward quarter-turn tests as the full sweep. Their
    // endpoints are ordered, and intervals need only visit overlaps.
    static const auto turns=[] {
        std::array<Interval,21> v{};
        for (int i=-10;i<=10;++i) v[i+10]=pi_interval()*Interval(i*.5);
        return v;
    }();
    for (int k=-10;k<=10;++k) {
        if (turns[k+10].hi<x.lo) continue;
        if (turns[k+10].lo>x.hi) break;
        int q=(k%4+4)%4;
        if (q==1 || q==3) r.sin=hull(r.sin,Interval(q==1?1:-1));
        else r.cos=hull(r.cos,Interval(q==0?1:-1));
    }
    return Result<SinCos>::success(r);
}
Result<Interval> det_atan2(Interval y, Interval x) {
    if (!x.finite() || !y.finite() || (x.contains(0)&&y.contains(0)))
        return Result<Interval>::failure(Status::Unsupported,"undefined argument enclosure");
    Interval r=Interval::empty();
    bool unwrap=x.hi<0 && y.contains(0);
    for (double xx:{x.lo,x.hi}) for (double yy:{y.lo,y.hi}) {
        auto a=atan_scalar(yy,xx);
        if (!a) return a;
        if (unwrap && yy<0) *a.value=*a.value+pi_interval()*Interval(2);
        r=hull(r,*a.value);
    }
    return Result<Interval>::success(r);
}
} // namespace Proof::GK
