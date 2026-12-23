// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_SOURCE_MAP_H
#define PROOF_GK_SOURCE_MAP_H
#include "correspondence.h"

namespace Proof::GK {
// Local canonical progress [0,1] to original source parameter or back.
// The entire closed image is returned, including both ends of a pause.
// Use only with the immutable Pieces and the SourceRef of this same edge.
Result<Interval> source_range(Pieces const &,SourceRef const &,Interval,bool inverse,Work &);

namespace Detail {
// Restrict a certified stretch to two tied oriented occurrences. Rounding
// the endpoints does not license an affine replacement for a projection.
Relation atomic_map(Pieces const &,Relation const &,Traversal,Traversal,Work &);
bool affine_pair(Pieces const &,Relation const &,Work &);
}
}
#endif
