// SPDX-License-Identifier: GPL-2.0-or-later
#include "area.h"
#include "face-detail.h"
#include "api.h"
#include "arc-decode.h"
#include <cmath>

namespace Proof::GK {
namespace {
using Area = Result<Interval>;
Area checked(Interval v)
{
    return v.finite() ? Area::success(v) : Area::failure(Status::NumericalFailure,"unbounded area");
}

// integral B_i^n B_j^(n-1) = choose(n,i) choose(n-1,j) / (2n choose(2n-1,i+j)).
// The n in the derivative cancels. Subtract the origin before forming products.
Area polynomial(IPoint const *p, unsigned n)
{
    constexpr int choose[][6]={{1},{1,1},{1,2,1},{1,3,3,1},{1,4,6,4,1},{1,5,10,10,5,1}};
    if (n==1) return checked(cross(p[0],p[1])*Interval(.5));
    Interval sum;
    for (unsigned i=0;i<=n;++i) for (unsigned j=0;j<n;++j) {
        auto factor=divide(Interval(choose[n][i]*choose[n-1][j]),Interval(4*choose[2*n-1][i+j]));
        if (!factor) return factor;
        sum=sum+cross(p[i],p[j+1]-p[j])* *factor.value;
    }
    return checked(sum);
}
}

Interval Detail::integral(Segment const &s,IPoint origin,Work &w)
{
    step<Cost::Interval>(w);
    if (auto &e=s.arc) {
        return (cross(e->c-origin,s.controls[s.degree]-s.controls[0])+
                cross(e->u,e->v)*(e->theta_b-e->theta_a))*Interval(.5);
    }
    IPoint p[4];
    for (unsigned j=0;j<=s.degree;++j) p[j]=s.controls[j]-origin;
    return take(polynomial(p,s.degree));
}

Result<Interval> area_term(Primitive const &s, Geom::Affine const &m, IPoint origin, double eps, Work &w)
{
    if (auto c=w.charge(Cost::Interval); !c) return Area::failure(c.status,c.detail);
    auto a=page_point(s.start,m), b=page_point(s.command.end,m);
    if (!a) return Area::failure(a.status,a.detail);
    if (!b) return Area::failure(b.status,b.detail);
    auto const &controls=s.command.controls;
    IPoint p[4]={*a.value-origin};
    unsigned degree=1;
    if (auto arc=std::get_if<ArcTo>(&controls)) {
        auto r=decode_svg_segment({s.start,s.command.end,arc->rx,arc->ry,arc->degrees,
                                   arc->large_arc,arc->sweep,m},eps);
        if (!r) return Area::failure(r.status,r.detail);
        if (std::holds_alternative<std::monostate>(*r.value)) return checked(Interval(0));
        if (auto e=std::get_if<DecodedArc>(&*r.value)) {
            // The constant centre integrates against the exact endpoint difference.
            return checked((cross(e->c-origin,*b.value-*a.value)
                           +cross(e->u,e->v)*(e->theta_b-e->theta_a))*Interval(.5));
        }
    } else if (auto q=std::get_if<Point>(&controls)) {
        auto t=page_point(*q,m);
        if (!t) return Area::failure(t.status,t.detail);
        p[degree++]=*t.value-origin;
    } else if (auto cubic=std::get_if<std::array<Point,2>>(&controls)) {
        for (auto q:*cubic) {
            auto t=page_point(q,m);
            if (!t) return Area::failure(t.status,t.detail);
            p[degree++]=*t.value-origin;
        }
    }
    p[degree]=*b.value-origin;
    return polynomial(p,degree);
}

Result<Interval> signed_area(Subpath const &path, Geom::Affine const &m, double eps, Work &w)
{
    if (!(eps>0 && std::isfinite(eps))) return Area::failure(Status::InvalidInput,"area epsilon");
    auto o=page_point(path.start,m);
    if (!o) return Area::failure(o.status,o.detail);
    Point start=path.start;
    Interval sum;
    for (auto const &command:path.commands) {
        auto a=area_term({start,command},m,*o.value,eps,w);
        if (!a) return a;
        sum=sum+*a.value;
        start=command.end;
    }
    // The closing line passes through the chosen origin, hence contributes zero.
    if (auto c=w.poll(); !c) return Area::failure(c.status,c.detail);
    return checked(sum);
}
} // namespace Proof::GK
