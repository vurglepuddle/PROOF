// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_CORRESPONDENCE_H
#define PROOF_GK_CORRESPONDENCE_H
#include "pair-cover.h"

namespace Proof::GK {
// All parameters are absolute in the same immutable Pieces. A zero span is a
// pause. Trees own their children. Keep them with their original source store.
struct Traversal {
    size_t segment;
    double from,to;
    Interval domain() const { return from<to?Interval(from,to):Interval(to,from); }
    bool operator==(Traversal const &) const = default;
};
using Relation=std::shared_ptr<Correspondence const>;
// A generator's later certificate owns the root brackets and end margins.
// x and y are in ascending parameter order. Include exact endpoint pairs.
// Foot margins are the two outer intervals ending at the first/last roots.
struct MapKnot { Interval x,y; };
struct GeneratorBlock {
    enum class Kind { Foot, Evolute } kind;
    std::vector<MapKnot> knots; // up to 65 per block
    double first_margin=0,last_margin=0; // certified end errors
};
struct Correspondence {
    enum class Form { Linear, Projected, Joined, Composed, Reversed, Restricted, Bracketed, Transposed, Clamped } form;
    Traversal a,b;
    double tube;
    Point axis{0,0};
    Relation left{},right{};
    unsigned depth=1;
    std::shared_ptr<GeneratorBlock const> block{};
};
// Trusted input is a certified Match from this cover. Do not synthesize
// matches from overlapping boxes. Preserve both children even at a pause.
Result<Relation> correspondence(Match const &,Work &);
Result<Relation> concatenate(Relation const &,Relation const &,Work &);
Result<Relation> compose(Relation const &,Relation const &,Work &);
Result<Relation> reverse_map(Relation const &,Work &);
Result<Relation> transpose_map(Relation const &,Work &);
Result<Relation> restrict_map(Pieces const &,Relation const &,Traversal,Traversal,Work &);
Result<Interval> mapped(Pieces const &,Relation const &,Interval source,bool inverse,Work &);

namespace Detail {
Result<Relation> clamped_map(Relation const &,Traversal,Traversal,double certified_tube,Work &);
bool aligned_lines(Pieces const &,Correspondence const &); // projected endpoints coincide exactly
Result<Relation> connector(Traversal,Traversal,double certified_tube,Work &);
// Internal storage only. Requires an already proved increasing §6 map. No
// fit route is enabled by accepting a well-formed table. Queries enclose
// between knots and may need refinement by that producer before a weld.
Result<Relation> retain_brackets(Traversal,Traversal,double,GeneratorBlock const &,Work &);
// axis must already be certified increasing over the oriented traversal.
// Invert the clamped projection, retaining all possible parameter values.
// Optional derivative hull must cover this entire traversal.
Interval invert(Pieces const &,Traversal,IPoint axis,Interval x,Work &,IPoint const *first=nullptr);
}
}
#endif
