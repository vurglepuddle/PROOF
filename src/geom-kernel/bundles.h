// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_BUNDLES_H
#define PROOF_GK_BUNDLES_H
#include "events.h"
#include "source-map.h"

namespace Proof::GK {
// All indices refer to the same immutable vertex attempt. Members of an
// edge follow canonical direction. first/last index occurrences, not nodes.
struct Member { size_t first,last; SourceRef source; };
struct Weight { size_t operand; int64_t winding; };
struct BundleEdge {
    size_t begin,end; // half-open in members, canonical first
    size_t weights_begin,weights_end;
    double spread;
};
struct BundleProof {
    size_t stretch;
    Relation map; // restricted witness in the original stretch direction
};
struct Bundles {
    std::vector<BundleEdge> edges;
    std::vector<Member> members;
    std::vector<Weight> weights; // sparse, includes zero and cutter entries
    std::vector<BundleProof> proofs;
};
Result<Bundles> bundles(InputSet const &,Pieces const &,Contacts const &,Vertices const &,Work &);
}
#endif
