// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_STRICT_MAP_H
#define PROOF_GK_STRICT_MAP_H
#include "disks.h"
#include "strict-pair.h"
namespace Proof::GK {
// Keep the immutable Emission, its owning attempt and this proof together.
// exterior.segments[i] is the complete emitted part i. Its initial ranges
// are the kept collars. Strict roots and dependencies index those ranges.
struct StrictMap {
    Pieces exterior;
    Disks disks;
    StrictCover proof;
};
Result<StrictMap> strict_map(Emission const &,Vertices const &,Bundles const &,double eps,Work &);
}
#endif
