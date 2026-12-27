// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_DISKS_H
#define PROOF_GK_DISKS_H
#include "emit.h"
namespace Proof::GK {
// Immutable attempt indices. Strand 2*i starts part i, 2*i+1 leaves its
// final point in reverse. Parameters are in the stored forward direction.
struct Strand {
    size_t vertex;
    double inside=0,outside=0;
    Point axis;          // D2, in the outward direction
    IPoint exit;         // enclosure relative to centre at the exact radius
    Interval quarter;    // D6, normalized low, possibly high >= 4
};
struct Disk {
    Point centre;
    double radius=0;
    size_t first=0,last=0; // half-open range of rotation
    size_t proof=0,stop=0; // S2 comparisons
    double cut=0; // strict gap ends at this low quarter, before S2 sorting
};
struct OrderProof {
    size_t earlier,later;
    Point axis;
    Interval lower_curve,upper_curve; // G values, lower_curve.hi < upper_curve.lo
    bool identity;
};
// Leaves name the part (D1) or disk (D5). Internal nodes retain both
// dependencies. A moved box invalidates its ancestors and queries reaching
// either its old or new extent. Always invalidate incident disks too.
struct DiskNode { IPoint box; size_t left,right; };
struct Disks {
    std::vector<Disk> nodes; // original vertex IDs followed by promoted arc joins
    std::vector<Strand> strands;
    std::vector<size_t> rotation; // increasing cyclic order per disk
    std::vector<OrderProof> proofs;
    std::vector<DiskNode> parts,neighbours; // D1 and D5 replay trees, root zero
};
}
#endif
