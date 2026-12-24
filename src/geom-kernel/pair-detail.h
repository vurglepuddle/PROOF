// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_PAIR_DETAIL_H
#define PROOF_GK_PAIR_DETAIL_H
#include "pair-cover.h"

namespace Proof::GK { struct Strand; }
namespace Proof::GK::Detail {
Point centre(IPoint);
IPoint vector_box(Point);
IPoint endpoint(Piece const &,bool end);
std::optional<Point> common_axis(Piece const &,Piece const &,bool reverse,Projection);
std::optional<bool> declared(Pieces const &,Range,Range);
Interval distances(Piece const &,Piece const &);
double paired_controls(Bounds,Bounds,bool reverse);
std::optional<double> projection_tube(Piece const &,Piece const &,bool reverse,Point axis,
                                      bool require_overlap=true);
// Re-certify one relation for a group of overlapping matched ranges.
std::optional<Match> spanning_match(Pieces const &,Range,Range,Range,Range,bool,Work &);
using LeafTest=bool (*)(Pieces const &,Piece const &,Piece const &,Terminal &,Work &);
void tile(Pieces const &,PairPlan const &,std::vector<Terminal> &,double stop,LeafTest,Work &,
          Cover *cover=nullptr,bool replay=false,size_t *strict_separated=nullptr,
          std::span<unsigned char> rejected={},std::span<Strand const> exits={});
}
#endif
