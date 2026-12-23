// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_SPATIAL_INDEX_H
#define PROOF_GK_SPATIAL_INDEX_H
#include "pieces.h"

namespace Proof::GK {
// Immutable once built. A node encloses order[begin..end), indexing initial
// pieces in the associated Pieces. The root is node zero unless the tree is empty.
struct BoxNode {
    IPoint box;
    size_t begin,end,left=0,right=0;
    bool leaf() const { return end-begin==1; }
};
struct IndexCull { size_t first,second; double gap; }; // node product strictly outside eps/2
struct PendingPair { Range first,second; };
struct Diagonal {
    Range range;
    std::optional<Point> axis; // no axis means AllPairs
    double upper=0;             // used only for AllPairs
    Projection proof=Projection::Strict; // only HalfLength supplies an arclength bound
};
// Each product also accounts for its transpose. Only pending needs the pair
// cover. Self diagonals never exempt a distinct rectangle or an adjacent piece.
// Keep the source collection unchanged and alive when using these indices.
struct PairPlan {
    std::vector<size_t> order;
    std::vector<BoxNode> nodes;
    std::vector<IndexCull> culls;
    std::vector<Diagonal> diagonal;
    std::vector<PendingPair> pending;
};
Result<PairPlan> plan_pairs(Pieces const &,Work &);
namespace Detail {
Result<PairPlan> strict_index(Pieces const &,Work &);
}
}
#endif
