// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_CONES_H
#define PROOF_GK_CONES_H
#include "types.h"

namespace Proof::GK {
// Directions generate the positive cone, not a bound on derivative magnitude.
// Keep uncertain zeros. Every projection proof fails on an undecidable sign.
struct Directions {
    std::array<IPoint,3> generators{};
    unsigned count=0;
};
enum class Projection { Strict, HalfLength };
bool projects(Directions const &,Point axis,Projection);
std::optional<Point> find_axis(Directions const &,Projection);
}
#endif
