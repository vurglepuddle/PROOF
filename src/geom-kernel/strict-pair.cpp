// SPDX-License-Identifier: GPL-2.0-or-later
#include "strict-pair.h"
#include "pair-detail.h"
#include "checked.h"

namespace Proof::GK {
namespace {
using namespace Detail;
bool separate(Pieces const &p,Piece const &a,Piece const &b,Terminal &r,Work &)
{
    if (r.distances.lo>0) return true;
    if (auto through=declared(p,a.range,b.range)) {
        if (auto d=common_axis(a,b,false,Projection::Strict)) {
            r.witness=Joint{*through,*d};
            return true;
        }
    }
    return false;
}
}

Result<StrictCover> strict_pairs(Pieces const &p,Work &w)
{
    return checked([&] {
        StrictCover result{take(strict_index(p,w)),{}};
        // 8 times 2^-52 M2 = floor/512. No user epsilon enters a strict test.
        tile(p,result.index,result.leaves,take(numeric_floor(p.magnitude))/512,separate,w);
        return result;
    });
}
} // namespace Proof::GK
