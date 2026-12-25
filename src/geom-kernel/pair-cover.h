// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_PAIR_COVER_H
#define PROOF_GK_PAIR_COVER_H
#include "spatial-index.h"

namespace Proof::GK {
// A box is an unoriented product in original parameter units. Its proof
// refers to the same immutable Pieces as the retained index and diagonals.
struct Apart { double radial_gap=0; }; // positive for the circular radial projection proof
struct Joint {
    bool first_ends; // A.end=B.start, otherwise B.end=A.start
    Point axis;      // both increasing, unless transverse_sign is nonzero
    int transverse_sign=0; // ordered A,B generators, kappa=1/4
};
struct Cross {
    double t,u,residual;
    int sign; // same strict sign for every generator pair, kappa=1/4
};
enum class Pairing { AllPairs, Affine, Angle, Projection };
struct Match {
    Range a,b; // restricted ranges, in ascending storage order
    bool reverse=false, ambiguous=false;
    Pairing kind=Pairing::AllPairs;
    Point axis{0,0}; // cone along A, B reversed when requested
    double tube=0;
};
struct Terminal {
    PendingPair box;
    Interval distances;
    std::variant<Apart,Joint,Cross,Match> witness;
};
struct Cover {
    // For a large star of straight sides, endpoint 2*i+end -> exact
    // common endpoint or SIZE_MAX. Recheck every spoke on emission.
    std::vector<size_t> centres;
    size_t radial_pairs=0;
    PairPlan index; // pending lists the roots of the completed tiling
    std::vector<Terminal> leaves;
    size_t apart=0; // includes the ones retained for replay
    struct Hulls { Bounds a,b; };
    std::vector<Hulls> replay; // test only, parallel to the unabridged leaves
};
Result<Cover> pair_cover(Pieces const &,Work &,bool replay=false);
}
#endif
