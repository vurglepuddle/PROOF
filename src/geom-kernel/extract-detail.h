// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_EXTRACT_DETAIL_H
#define PROOF_GK_EXTRACT_DETAIL_H
#include "map-detail.h"

namespace Proof::GK::Detail {
// One selected map for the entire command, including shared boundaries.
// Missing sides carry absent. Boundary walks use original directed side IDs.
struct Ring {
    size_t shape,contour;
    std::vector<size_t> walk;
};
struct Portion {
    size_t use=absent; // twice the output primitive, plus the reversal bit
    Span span{};
};
struct Selection {
    Arrangement const &a;
    Work &w;
    std::vector<size_t> part,degree;
    std::vector<Ring> rings;
    explicit Selection(Arrangement const &a,Work &w):a(a),w(w),
        part(storage<size_t>(a.t.sides.size(),w,absent)),degree(storage<size_t>(a.nodes.size(),w)) {}
};
struct Output {
    std::vector<Portion> portions;
    std::vector<size_t> ends; // original outgoing sides, one at each output end
    std::vector<Emitted> edges;
    std::vector<size_t> proposals; // output ids, shared by both uses
    std::vector<ArcReadback> arcs;
    double error=0;
    size_t splices=0;
    bool changed=false;
};
Output simplify(Selection const &,bool,std::span<unsigned char const> blocked={});
bool delta(Selection const &,Output const &,Diagnostics &,std::span<unsigned char> blocked={},bool backwards=false);
}
#endif
