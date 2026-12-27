// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_STRETCHES_H
#define PROOF_GK_STRETCHES_H
#include "gaps.h"

namespace Proof::GK {
enum class Contact { End, Crossing, Touch, Bundle, Distinct, TwoRoots };
struct Stretch {
    Relation map;
    size_t begin,end; // half-open origin list in Contacts::near
    Fork entry,exit;
    Contact contact=Contact::Bundle;
    bool short_pair=false,ambiguous=false,needs_disk=false;
    Gap gap;
    bool opposed=false; // Exact end-to-start contact under a common strict projection.
};
// Keep the cover alive. Joint and Cross entries are indices, not a second
// mutable copy of their evidence. All replacements are conditional until
// rechecked on emitted geometry. A failed order check restores the bundle.
struct Contacts {
    std::vector<size_t> joint,cross,near;
    std::vector<Stretch> stretches;
};
// Optional shared-anchor and overlapping-domain extension of the convex gap test.
// Use the same immutable input that produced p. Run before closure.
Result<bool> source_seams(InputSet const &,Pieces const &,Contacts &,Work &);
// Alternative partition of the same cover, before event insertion.
Result<bool> regroup(Pieces const &,Cover const &,Contacts &,Work &);
Result<Contacts> contacts(Pieces const &,Cover const &,Work &);
}
#endif
