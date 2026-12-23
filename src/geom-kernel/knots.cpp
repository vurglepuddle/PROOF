// SPDX-License-Identifier: GPL-2.0-or-later
#include "pieces.h"
#include "checked.h"
#include "roots.h"
#include <algorithm>
#include <numeric>

namespace Proof::GK::Detail {
namespace {
void suggest(Knots &k,Interval t)
{
    if (!t.finite() || t.lo<=0 || t.hi>=1) return;
    if (k.count==k.t.size()) fail(Status::LimitExceeded,"knot suggestions");
    k.t[k.count++]=std::midpoint(t.lo,t.hi);
}

void angles(Knots &k,DecodedArc const &e,Interval phase,bool quarters)
{
    auto pi=pi_interval();
    for (int j=-8;j<=8;++j) {
        auto angle=phase+pi*Interval(quarters?.5*j:j);
        if (auto t=parameter_at(e,angle)) suggest(k,*t.value);
    }
}

void polynomial(Knots &k,Segment const &s,Work &w)
{
    auto roots=[&](std::array<Interval,3> const &v) {
        // The two coordinate searches also suggest all stationary parameters.
        auto out=take(enclose_roots({v.data(),s.degree},std::min(w.limits.depth,32u),w));
        for (unsigned i=0;i<out.count;++i) suggest(k,out.ranges[i]);
    };
    auto const &[a,b,c]=s.first;
    roots({a.x,b.x,c.x});
    roots({a.y,b.y,c.y});
    if (s.degree!=3) return;
    roots({cross(a,b)*Interval(2),cross(a,c),cross(b,c)*Interval(2)});

    // If C(t)=C(u), t!=u, the cubic's power coefficients satisfy
    // A(t²+tu+u²)+B(t+u)+C=0. Singular or ambiguous hints are optional.
    auto A=(a-b*Interval(2)+c)*take(divide(Interval(1),Interval(3)));
    auto B=b-a;
    auto det=cross(A,B);
    auto sum=divide(-cross(A,a),det), quad=divide(cross(B,a),det);
    if (!sum || !quad) return;
    auto delta=sqrt(*quad.value*Interval(4)-square(*sum.value)*Interval(3));
    if (!delta) return;
    suggest(k,(*sum.value-*delta.value)*Interval(.5));
    suggest(k,(*sum.value+*delta.value)*Interval(.5));
}
}

Result<Knots> initial_knots(Segment const &s,Work &w)
{
    return checked([&] {
        Knots k;
        k.t[k.count++]=0;
        k.t[k.count++]=1;
        if (s.arc) {
            take(w.charge(Cost::Root,3));
            auto const &e=*s.arc;
            angles(k,e,Interval(0),true);
            if (auto phase=det_atan2(e.v.x,e.u.x)) angles(k,e,*phase.value,false);
            if (auto phase=det_atan2(e.v.y,e.u.y)) angles(k,e,*phase.value,false);
        } else if (s.degree>1 && !s.point) polynomial(k,s,w);
        std::sort(k.t.begin(),k.t.begin()+k.count);
        k.count=std::unique(k.t.begin(),k.t.begin()+k.count)-k.t.begin();
        return k;
    });
}
} // namespace Proof::GK::Detail
