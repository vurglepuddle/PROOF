// SPDX-License-Identifier: GPL-2.0-or-later
#include "cones.h"
#include <numeric>

namespace Proof::GK {
bool projects(Directions const &v,Point axis,Projection kind)
{
    if (!v.count || v.count>v.generators.size()) return false;
    IPoint d{Interval(axis[0]),Interval(axis[1])};
    auto length=norm(d);
    if (!length || !length.value->positive()) return false;
    for (unsigned i=0;i<v.count;++i) {
        auto g=v.generators[i];
        auto a=dot(g,d);
        if (!a.finite() || !a.positive()) return false;
        if (kind==Projection::HalfLength) {
            auto n=norm(g);
            if (!n) return false;
            auto required=*length.value * *n.value*Interval(.5);
            if (!required.finite() || a.lo<required.hi) return false;
        }
    }
    return true;
}

std::optional<Point> find_axis(Directions const &v,Projection kind)
{
    if (!v.count || v.count>v.generators.size()) return {};
    // Hints only. Recheck the exact chosen double against every generator.
    std::array<Point,3> hints;
    Point sum(0,0);
    for (unsigned i=0;i<v.count;++i) {
        auto g=v.generators[i];
        auto n=norm(g);
        if (!n || !n.value->hi) return {};
        hints[i]=Point(std::midpoint(g.x.lo,g.x.hi),std::midpoint(g.y.lo,g.y.hi))/n.value->hi;
        sum+=hints[i];
    }
    if (projects(v,sum,kind)) return sum;
    for (unsigned i=0;i<v.count;++i) {
        if (projects(v,hints[i],kind)) return hints[i];
        for (unsigned j=0;j<i;++j) {
            auto d=hints[i]+hints[j];
            if (projects(v,d,kind)) return d;
        }
    }
    return {};
}
} // namespace Proof::GK
