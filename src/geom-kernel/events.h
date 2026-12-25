// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_EVENTS_H
#define PROOF_GK_EVENTS_H
#include "stretches.h"
#include <span>

namespace Proof::GK {
// Internal indices borrow the immutable Pieces, Cover and Contacts for
// the same attempt. Rebuild from them to revoke an order optimization.
struct Place {
    size_t segment;
    double t;
    auto operator<=>(Place const &) const = default;
};
struct Occurrence {
    Place at;
    IPoint box;
    bool anchor() const { return at.t==0 || at.t==1; }
};
enum class LinkKind { Anchor, Joint, X, R, T, S, B };
struct Link {
    LinkKind kind;
    size_t a,b; // occurrence indices, in the order of the original pair
    double residual;
    // Anchor uses a segment, X and ordinary Joint a leaf, radial Joint
    // uses SIZE_MAX (see Cover::centres). The remaining links use a stretch.
    size_t evidence;
    Interval image{}; // B only, original image including pauses
    bool inverse=false; // B starts at b
};
struct Tie { size_t a,b; bool operator==(Tie const &) const = default; };
struct Run {
    size_t stretch;
    std::vector<Tie> ties; // monotone in traversal order after closure
};
struct Events {
    std::vector<Occurrence> cuts;
    std::vector<Link> links;
    std::vector<Run> runs;
    std::vector<size_t> conditional; // still subject to 2c, including Distinct
    std::vector<size_t> order; // indices sorted by source, then t
    std::vector<Tie> close; // adjacent B insertions requiring a common charged collapse
    size_t inserted=0,reused=0;
};
struct EventVertex {
    size_t representative; // index into Events::cuts
    Point position;
    double diameter,shift;
};
struct Drop { size_t first,last; double radius; }; // full hull about final position
struct Vertices {
    Events events;
    std::vector<EventVertex> nodes;
    std::vector<size_t> vertex; // every occurrence, including dropped ends
    std::vector<Drop> dropped; // sorted by first occurrence in path order
};
struct VertexOptions {
    bool contract=true;
    std::span<size_t const> revoke{}; // strictly increasing conditional stretch IDs
};
Result<Vertices> vertices(Pieces const &,Cover const &,Contacts const &,Work &,VertexOptions={});
}
#endif
