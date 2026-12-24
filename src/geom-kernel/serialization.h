// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_SERIALIZATION_H
#define PROOF_GK_SERIALIZATION_H
#include "types.h"
#include <span>

namespace Proof::GK {
// One native closed shape, before and after a proposed translation weld.
// Check the entire trajectory, including SVG endpoints and the arc cache.
Result<double> snap_error(Operand const &original, Subpath const &proposal, double eps, Work &);
// Exact ordered boundary of an extracted Shape and its independently parsed
// spelling, both in the same local frame, including an explicit closing edge.
// Returns a bound in local units. Never snap the spelling back to the intent.
Result<double> check_written(std::span<Subpath const> intent, std::span<Subpath const> written,
                             double eps, double allowance, Work &);
}
#endif
