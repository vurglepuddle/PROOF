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
// spelling, including an explicit closing edge. to_written maps the frame of
// the intent to that of the spelling, usually the same. Returns a bound in the
// spelling's units. Never snap the spelling back to the intent.
Result<double> check_written(std::span<Subpath const> intent, std::span<Subpath const> written,
                             double eps, double allowance, Work &, Geom::Affine const &to_written = {});
}
#endif
