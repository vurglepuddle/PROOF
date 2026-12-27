// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_ARRANGEMENT_H
#define PROOF_GK_ARRANGEMENT_H
#include "api.h"
#include "strict-map.h"

namespace Proof::GK {
struct Walk {
    size_t start,component;
    Interval area;
    size_t face=0;
};
struct Component {
    size_t start,vertices=0,sides=0,walks=0,outer=size_t(-1);
    IPoint box;
};
struct Cell {
    std::vector<size_t> walks,covering;
    Interval area; // exterior stores the signed sum of its boundary walks
};
// Addresses only the owning, unchanged attempt. Winding is face-major,
// including a zero for each cutter. Keep the walk partition for replay.
struct Topology {
    std::vector<Side> sides;
    std::vector<size_t> walk;
    std::vector<Walk> walks;
    std::vector<Component> components;
    std::vector<Cell> cells;
    std::vector<int64_t> winding;
};
struct Scene {
    InputSet const &in;
    Pieces const &p;
    Cover const &cover;
    Contacts const &contacts;
    Vertices const &v;
    Bundles const &b;
    Emission const &e;
    StrictMap const &strict;
};
Result<Topology> label(Scene const &,Diagnostics &,Work &);
// One bounded revocation of all promoted contacts, using the same ledger.
// Replace all downstream certificates; references into them become invalid.
Result<Topology> certify(InputSet const &,Pieces const &,Cover const &,Contacts const &,
                         Vertices &,Bundles &,Emission &,StrictMap &,Diagnostics &,Work &);
// From contacts through validation, including a single dependent rollback.
Result<Topology> construct(InputSet const &,Pieces const &,Cover const &,Contacts const &,
                           Vertices &,Bundles &,Emission &,StrictMap &,Diagnostics &,Work &);
// A point location query requires a certified ray, even for the exterior.
Result<size_t> locate(Map const &,Point,Work &);
Result<std::span<int64_t const>> winding(Map const &,size_t face);
}
#endif
