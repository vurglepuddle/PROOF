// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_EMIT_H
#define PROOF_GK_EMIT_H
#include "bundles.h"

namespace Proof::GK {
// Per traversal. Recognition and simplification have not run.
struct Movement {
    double spread=0, move=0, arithmetic=0, decoded=0, upper=0;
};
struct Emitted {
    Primitive geometry;
    size_t edge;              // whole parent in Bundles, including every simultaneous source
    Span progress;            // exact dyadics on that canonical edge
    Movement cost;
    bool reused=false;
    std::optional<size_t> arc; // index into Emission::arcs
};
// SVG is the continuous geometry for the map. Cache is readback evidence
// only. Never evaluate a map with lib2geom pointAt: Point::polar snaps
// near quadrant axes. A sink using that evaluator needs §8.3 or refuses.
struct ArcReadback { DecodedArc svg,cache; };
struct Emission {
    std::vector<Emitted> parts;
    std::vector<size_t> begin; // edge -> parts, with final sentinel
    std::vector<ArcReadback> arcs;
    size_t biased=0;
    double magnitude=0, perturbation=0, dropped=0, shift=0;
};
// Keep the entire immutable attempt alive. An edge ID addresses its weights,
// members and maps, their occurrences in Vertices and the original links,
// ties, drops, conditional orders and witnesses in Events, Contacts and Cover.
// Neither a split nor an EdgeUse in reverse changes any of those indices.
Result<Emission> emit(InputSet const &,Pieces const &,Vertices const &,Bundles const &,Work &,Contacts const *contacts=nullptr);
// Enclose the stored, continuous arc. EdgeUse reverses the parameter exactly.
Result<IPoint> emitted_arc_point(Emission const &,EdgeUse,double,Work &);
// member is relative to the parent edge. Query progress in traversal order,
// or invert an original parameter bracket. Empty inverse means no overlap.
Result<Interval> emitted_source(Pieces const &,Bundles const &,Emission const &,EdgeUse,
                                size_t member,Interval,bool inverse,Work &);
}
#endif
