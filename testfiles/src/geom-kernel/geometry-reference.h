// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_GEOMETRY_REFERENCE_H
#define PROOF_GK_GEOMETRY_REFERENCE_H
// Standalone test oracle. Do not include kernel predicates or numeric helpers here.
#include <boost/multiprecision/cpp_int.hpp>
#include <vector>

namespace GKTest::Ref {
using Q = boost::multiprecision::cpp_rational;
struct P { Q x, y; };
using Controls = std::vector<P>;
P evaluate(Controls const &, Q t);
Q integral(Controls const &); // signed half Green integral, without closing chord

// Count distinct regular interior feet, reporting side and end contacts
// separately. A singularity, continuum or invalid fixture is inconclusive.
struct Feet { int inside=0, side=0, ends=0; bool resolved=true; };
Feet normals(Controls const &, P sample, Q radius);
Feet quarter(P centre, P u, P v, P sample, Q radius); // affine quarter from c+u to c+v
Feet circle(P centre, Q spine_radius, P sample, Q pen_radius);

enum class Location { Out, Boundary, In };
// Use exact rational unit directions. A round sector spans the smaller
// counterclockwise turn between its rays. Supply bevel/miter vertices explicitly.
Location round_cap(P centre, P outward, P sample, Q radius);
Location round_join(P centre, P first, P last, P sample, Q radius);
Location polygon(Controls const &vertices, P sample); // simple polygon, either orientation
enum class Region { Ribbon, Inside, Outside, Outset, Inset };
// Only for resolved off-boundary samples. The caller classifies fill independently.
bool painted(Region, bool filled, int strip_and_patch_count);
}
#endif
