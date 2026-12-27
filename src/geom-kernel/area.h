// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_AREA_H
#define PROOF_GK_AREA_H
#include "types.h"

namespace Proof::GK {
// Half the Green integral on an actual emitted primitive, in page units squared.
// Use the same nearby page origin for every term in a closed walk. Reverse a
// contribution by negating its interval. A zero-containing sum has no sign.
Result<Interval> area_term(Primitive const &, Geom::Affine const &, IPoint origin, double eps, Work &);
// Fill convention, including the final chord even for an open subpath.
Result<Interval> signed_area(Subpath const &, Geom::Affine const &, double eps, Work &);
}
#endif
