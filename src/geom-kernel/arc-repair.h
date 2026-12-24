// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_ARC_REPAIR_H
#define PROOF_GK_ARC_REPAIR_H
#include "emit.h"

namespace Proof::GK::Detail {
// Internal §3.3 repair. The caller provides the canonical source restriction
// and permits reuse only for unchanged incidence in an unchanged frame.
struct ArcPart {
    Primitive geometry;
    Span progress;
    Movement cost;
    ArcReadback readback;
};
struct ArcParts { std::array<ArcPart,4> parts; unsigned count; bool reused; };
// Both commands have the same traversal. Include the analytic lib2geom cache.
double written_arc_error(DecodedArc const &, DecodedArc const &, Point, Point, ArcTo const &);
void bias_arc(Emitted &,ArcReadback &,int direction,double eps,Work &);
ArcParts repair_arc(DecodedArc const &,Range,IPoint,IPoint,Point,Point,
                    ArcTo const *reuse,double eps,Work &);
}
#endif
