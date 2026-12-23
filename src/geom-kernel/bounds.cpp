// SPDX-License-Identifier: GPL-2.0-or-later
#include "bounds.h"
#include "checked.h"
#include <algorithm>
#include <cmath>

namespace Proof::GK {
namespace {
using namespace Detail;
double gap(Interval a,Interval b)
{
    if (!a.finite() || !b.finite()) return 0;
    return std::max({0.,down(a.lo-b.hi),down(b.lo-a.hi)});
}
Interval projection(Bounds const &h,IPoint d)
{
    auto range=Interval::empty();
    for (auto p:h.points()) {
        auto v=dot(p,d);
        if (!v.finite()) fail(Status::NumericalFailure,"projection overflow");
        range=hull(range,v);
    }
    return range;
}
}

IPoint combined(IPoint a,IPoint b) { return {hull(a.x,b.x),hull(a.y,b.y)}; }

Result<Bounds> bound_controls(std::span<IPoint const> p)
{
    return checked([&] {
        take(numeric_environment());
        if (p.empty() || p.size()>4) fail(Status::InvalidInput,"control count");
        Bounds b;
        b.box=p.front();
        for (auto v:p) {
            if (!v.x.finite() || !v.y.finite()) fail(Status::NumericalFailure,"unbounded hull");
            b.controls[b.count++]=v;
            b.box=combined(b.box,v);
            if (b.count>1) b.radius=std::max(b.radius,take(norm(v-p[0])).hi);
        }
        return b;
    });
}

double box_gap(IPoint a,IPoint b) { return std::max(gap(a.x,b.x),gap(a.y,b.y)); }

Result<Interval> distance_bounds(Bounds const &a,Bounds const &b,std::span<Point const> axes)
{
    return checked([&] {
        take(numeric_environment());
        if (!a.count || !b.count || a.count>4 || b.count>4 || axes.size()>16)
            fail(Status::InvalidInput,"distance bounds size");
        double lo=box_gap(a.box,b.box),hi=0;
        auto first=take(norm(a.controls[0]-b.controls[0]));
        lo=std::max(lo,(first-Interval(a.radius)-Interval(b.radius)).lo);
        for (auto p:a.points()) for (auto q:b.points()) hi=std::max(hi,take(norm(p-q)).hi);
        for (auto axis:axes) {
            IPoint d{Interval(axis[0]),Interval(axis[1])};
            auto length=take(norm(d));
            if (!length.positive()) fail(Status::InvalidInput,"zero projection axis");
            double g=gap(projection(a,d),projection(b,d));
            lo=std::max(lo,take(divide(Interval(g),length)).lo);
        }
        Interval result(lo,hi);
        if (!result.finite()) fail(Status::NumericalFailure,"distance bounds");
        return result;
    });
}
} // namespace Proof::GK
