// SPDX-License-Identifier: GPL-2.0-or-later
#include "api.h"
#include "arc-decode.h"
#include "dd.h"
#include <algorithm>
#include <cmath>

namespace Proof::GK {
namespace {
// Keep exactly representable boundaries (e.g. 5 * a dyadic epsilon).
// A failed product transform still has a conservative interval fallback.
double upper_product(double a, double b)
{
    auto p = two_product(a,b);
    if (!p) return (Interval(a)*Interval(b)).hi;
    return p.value->lo > 0 ? up(p.value->hi) : p.value->hi;
}

double upper_sum(double a, double b)
{
    auto s = two_sum(a,b);
    if (!s) return (Interval(a)+Interval(b)).hi;
    return s.value->lo > 0 ? up(s.value->hi) : s.value->hi;
}

bool valid(Tolerances const &t, Entry const &e)
{
    for (double x : {t.eps,t.max_perturbation,t.offset_fit,t.arc_to_cubic,t.dash_position,
                     t.serialization,t.total,e.magnitude,e.sigma,e.dash})
        if (!std::isfinite(x) || x < 0) return false;
    if (e.radius && (!std::isfinite(*e.radius) || *e.radius <= 0 || t.offset_fit == 0)) return false;
    return e.sigma > 0 && t.total > 0 && (e.radius || e.dash == 0);
}
}

Result<double> page_scale(InputSet const &s, Geom::Affine const &m)
{
    using R = Result<double>;
    if (auto env=numeric_environment(); !env) return R::failure(env.status,env.detail);
    if (!(s.units_per_mm > 0 && s.output_scale > 0) ||
        !std::isfinite(s.units_per_mm) || !std::isfinite(s.output_scale))
        return R::failure(Status::InvalidInput,"invalid page scale");
    for (unsigned i=0; i<6; ++i)
        if (!std::isfinite(m[i])) return R::failure(Status::InvalidInput,"nonfinite pen map");
    // In two dimensions the singular values are half the sum and absolute
    // difference of the conformal and anti-conformal parts' doubled lengths.
    Interval a(m[0]), b(m[1]), c(m[2]), d(m[3]);
    auto p=norm({a+d,b-c}), q=norm({a-d,b+c});
    auto det=abs(a*d-b*c);
    if (!p || !q || !det.positive() || !det.finite())
        return R::failure(Status::Unsupported,"uncertified pen inverse");
    double stretch=((*p.value+*q.value)*Interval(.5)).hi;
    if (m[1]==0 && m[2]==0) {
        stretch=std::max(std::abs(m[0]),std::abs(m[3]));
        if (std::ldexp(stretch,-20)>std::min(std::abs(m[0]),std::abs(m[3])))
            return R::failure(Status::Unsupported,"pen condition limit");
    } else if (upper_product(stretch,stretch) > std::ldexp(det.lo,20)) {
        return R::failure(Status::Unsupported,"uncertified pen condition");
    }
    auto unit=divide(Interval(1000),Interval(s.units_per_mm));
    if (!unit) return R::failure(Status::Unsupported,"page scale overflow");
    double sigma=upper_product(upper_product(stretch,s.output_scale),unit.value->hi);
    if (!(sigma>0 && std::isfinite(sigma))) return R::failure(Status::Unsupported,"page scale range");
    return R::success(sigma);
}

Result<Budget> admit(Tolerances const &t, Entry const &e)
{
    using R = Result<Budget>;
    if (auto env=numeric_environment(); !env) return R::failure(env.status,env.detail);
    if (!valid(t,e)) return R::failure(Status::InvalidInput,"invalid tolerances or metric space");
    if (t.total>1 || e.dash>t.dash_position)
        return R::failure(Status::Unsupported,"physical print ceiling");
    auto floor=numeric_floor(e.magnitude);
    if (!floor) return R::failure(floor.status,floor.detail);
    Budget b{*floor.value,t.eps==0 ? *floor.value : t.eps,0};
    if (b.eps < b.floor) return R::failure(Status::Unsupported,"epsilon below numeric floor");
    if (e.radius) {
        if (t.eps!=0) return R::failure(Status::Unsupported,"stroke does not accept a weld");
        auto fit=divide(Interval(t.offset_fit),Interval(e.sigma));
        auto left=divide(Interval(t.total)-Interval(e.dash)-Interval(t.serialization),Interval(e.sigma));
        if (!fit || !left || !left.value->positive())
            return R::failure(Status::Unsupported,"no stroke budget");
        b.fit=std::min(fit.value->lo,*e.radius/4);
        // Division by a power of two is exact for normal results.
        if (b.fit/64 < std::numeric_limits<double>::min())
            return R::failure(Status::Unsupported,"stroke fit underflow");
        b.transition=b.fit/8;
        auto reserve=divide(*left.value*Interval(8),Interval(19));
        if (!reserve) return R::failure(Status::Unsupported,"stroke reserve overflow");
        auto permitted=divide(*reserve.value-Interval(b.fit)-Interval(b.transition),Interval(5));
        if (!permitted || b.floor > permitted.value->lo)
            return R::failure(Status::Unsupported,"coordinates too large for the outline budget");
        b.permitted_eps=permitted.value->lo;
        b.eps=std::max(b.floor,std::min(b.fit/64,b.permitted_eps));
    }
    b.perturbation=upper_product(5,b.eps);
    double page=upper_product(e.sigma,b.perturbation);
    if (!std::isfinite(page) || page>t.max_perturbation)
        return R::failure(Status::Unsupported,"weld exceeds max_perturbation");
    if (!e.radius && upper_sum(upper_sum(page,e.convert_arcs?t.arc_to_cubic:0),t.serialization)>t.total)
        return R::failure(Status::Unsupported,"tolerances exceed the stated total");
    return R::success(b);
}

Result<Metrics> page_metrics(Tolerances const &t, Entry const &e, Metrics const &local, double conversion)
{
    using R = Result<Metrics>;
    auto entry=admit(t,e);
    if (!entry) return R::failure(entry.status,entry.detail);
    if (!std::isfinite(conversion) || conversion<0)
        return R::failure(Status::InvalidInput,"invalid conversion");
    if (conversion > (e.convert_arcs?t.arc_to_cubic:0))
        return R::failure(Status::Unsupported,"conversion exceeds allowance");
    auto page=local;
    for (auto m : {&page.extra,&page.missing,&page.boundary}) {
        if (m->bound<0 || !std::isfinite(m->bound) ||
            !std::isfinite(m->where[0]) || !std::isfinite(m->where[1]))
            return R::failure(Status::InvalidInput,"invalid local metric");
        m->bound=upper_sum(upper_sum(upper_sum(upper_product(e.sigma,m->bound),conversion),e.dash),t.serialization);
        if (!std::isfinite(m->bound) || m->bound>t.total)
            return R::failure(Status::NumericalFailure,"final metric exceeds total");
    }
    return R::success(page);
}
} // namespace Proof::GK
