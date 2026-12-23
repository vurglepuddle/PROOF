// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_ROOTS_H
#define PROOF_GK_ROOTS_H
#include "interval.h"
#include "work-limits.h"
#include <array>
#include <span>

namespace Proof::GK {
// Closed brackets cover every possible zero on [0,1]. They may contain no
// roots or several. Never use their centres for a sign or existence decision.
// On overflow merge adjacent search ranges, preserving the entire cover.
struct RootCover {
    std::array<Interval,16> ranges{};
    unsigned count=0;
    bool identically_zero=false;
};
// Bernstein coefficients, degree 0..5. Depth is the requested search resolution.
Result<RootCover> enclose_roots(std::span<Interval const>,unsigned depth,Work &);
}
#endif
