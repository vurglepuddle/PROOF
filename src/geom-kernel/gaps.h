// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_GAPS_H
#define PROOF_GK_GAPS_H
#include "correspondence.h"
namespace Proof::GK {
// The axis points forward on A. side is the signed order of B minus A
// along the left normal. Zero means unresolved, unless a path really ends.
struct Fork {
    bool path_end=false;
    int side=0;
    Traversal a{},b{}; // sample to match on entry, match to sample on exit
    Point axis{};
    double x=0;
    Interval difference;
};
struct GapLink { double t,u,residual; Interval root; };
struct Gap {
    enum class Decision { Bundle, Distinct, TwoRoots, Touch, OneRoot } decision=Decision::Bundle;
    Point axis{};
    int side=0;
    Interval domain,minimum;
    double curvature_lower=0;
    std::array<GapLink,2> links{};
};
// The caller supplies a certified correspondence. Optimizations remain
// conditional on the order check on the eventual emitted primitives.
Result<Fork> probe_fork(Pieces const &,Correspondence const &,bool exit,Work &);
Result<Gap> convex_gap(Pieces const &,Correspondence const &,Fork const &,Fork const &,Work &);
}
#endif
