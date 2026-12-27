// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_PIECES_H
#define PROOF_GK_PIECES_H
#include "arc-decode.h"
#include "bounds.h"
#include "cones.h"

namespace Proof::GK {
// Immutable page-frame source. For an arc the two controls are the true
// endpoint enclosures. For polynomials first[] holds the source derivative.
struct Segment {
    SourceRef source;
    std::array<IPoint,4> controls{};
    unsigned degree=1;
    std::array<IPoint,3> first{};
    std::optional<DecodedArc> arc;
    bool point=false;
    std::optional<size_t> next; // Only a declared consecutive, bit-identical source join.
    std::optional<size_t> previous;
    bool path_start=false,path_end=false;
    // A zero first difference is stored exactly only for equal controls.
    // The cubic then traces the same oriented segment via t²(3-2t).
    bool line_image() const {
        auto zero=[](IPoint d) { return d.x.lo==0 && d.x.hi==0 && d.y.lo==0 && d.y.hi==0; };
        return !arc && (degree==1 || (degree==3 && zero(first[0]) && zero(first[2])));
    }
};
struct Range {
    size_t segment;
    double a=0,b=1;
    unsigned depth=0;
};
// Derivatives and curvature numerator use the original normalized parameter.
// The control hull and derivative generators belong to this restriction only.
struct Piece {
    Range range;
    Bounds bounds;
    Directions directions;
    IPoint first,second;
    Interval curvature_numerator;
    bool point=false;
};
struct Pieces {
    std::vector<Segment> segments;
    std::vector<Piece> initial;
    double magnitude=0,eps=0;
};
// Borrow the source for each restriction. Never subdivide a rounded child.
Result<Piece> restrict_piece(Pieces const &,Range,Work &);
Result<IPoint> evaluate(Pieces const &,size_t segment,double t,Work &);
Result<std::array<Range,2>> bisect(Range,Work &);
Result<Pieces> make_pieces(InputSet const &,double eps,Work &);

namespace Detail {
IPoint line_value(Segment const &,double t);
// Bounded scratch for derivative/inflection brackets, loop and angle hints.
struct Knots { std::array<double,64> t{}; unsigned count=0; };
Result<Knots> initial_knots(Segment const &,Work &);
}
}
#endif
