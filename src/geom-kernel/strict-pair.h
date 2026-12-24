// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_STRICT_PAIR_H
#define PROOF_GK_STRICT_PAIR_H
#include "pair-cover.h"
namespace Proof::GK {
// Supply emitted primitives with initial restricted to all kept ranges, including
// collars. Only strict separation, strict monotonicity and local joints apply.
struct StrictCover { PairPlan index; std::vector<Terminal> leaves; size_t separated=0; };
Result<StrictCover> strict_pairs(Pieces const &,Work &,bool compact=false);
}
#endif
