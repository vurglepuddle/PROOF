// SPDX-License-Identifier: GPL-2.0-or-later
#include "det-math.h"
#include "det-math-coefficients.h"
#include <algorithm>
#include <cmath>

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
Result<SinCos> det_sincos(double x) {
    if (auto env=numeric_environment(); !env) return Result<SinCos>::failure(env.status,env.detail);
    if (!std::isfinite(x)) return Result<SinCos>::failure(Status::InvalidInput,"nonfinite angle");
    if (std::abs(x)>supported_angle) return Result<SinCos>::failure(Status::Unsupported,"angle exceeds 16 radians");
    if (x==0) return Result<SinCos>::success({Interval(x),Interval(1)});
    if (std::abs(x)<=0x1p-27)
        return Result<SinCos>::success({x>0?Interval(down(x),x):Interval(x,up(x)),Interval(down(1),1)});
    int n=static_cast<int>(std::round(x/pio2[0]));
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
Result<SinCos> det_sincos(Interval x) {
    if (!x.finite()) return Result<SinCos>::failure(Status::InvalidInput,"nonfinite angle interval");
    auto a=det_sincos(x.lo),b=det_sincos(x.hi);
    if (!a || !b) return Result<SinCos>::failure(Status::Unsupported,"angle exceeds supported range");
    SinCos r{hull(a.value->sin,b.value->sin),hull(a.value->cos,b.value->cos)};
    for (int k=-10;k<=10;++k) {
        if (intersection(pi_interval()*Interval(k*.5),x).is_empty()) continue;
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
