// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_BOUNDS_H
#define PROOF_GK_BOUNDS_H
#include "types.h"
#include <span>

namespace Proof::GK {
// Closed hull enclosure. Ordered controls start at the first endpoint.
// For a conic the middle vertex is the intersection of the two tangents.
struct Bounds {
    std::array<IPoint,4> controls{};
    unsigned count=0;
    IPoint box;
    double radius=0; // upper distance to controls from controls[0]
    std::span<IPoint const> points() const { return {controls.data(),count}; }
};
IPoint combined(IPoint,IPoint);
Result<Bounds> bound_controls(std::span<IPoint const>);
double box_gap(IPoint,IPoint); // proven lower bound, 0 if inseparable
// Encloses all pair distances. Additional projection axes need not be unit.
Result<Interval> distance_bounds(Bounds const &,Bounds const &,std::span<Point const> axes={});
}
#endif
