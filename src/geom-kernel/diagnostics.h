// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_DIAGNOSTICS_H
#define PROOF_GK_DIAGNOSTICS_H
#include "types.h"

namespace Proof::GK {

// Local certified upper bound and a location attaining the reported maximum.
// Missing paint is OUT depth. Boundary is the output-to-target direction only.
struct Metric { double bound; Point where; };
struct Metrics { Metric extra, missing, boundary; };

// Owned evidence, including all affected sources even if no edge survived.
struct Collapse {
    Point where;
    double size;
    bool estimate;
    std::string reason;
    std::vector<SourceRef> sources;
};

// Operation-owned snapshot. No metrics means no region proof. Never treat
// zero diagnostic comparisons or a failed operation as a certified result.
struct Diagnostics {
    double units_per_mm = 0, output_scale = 0, sigma = 0;
    double requested_eps = 0, used_eps = 0, max_shift = 0, max_spread = 0;
    double drop_radius = 0, perturbation = 0, area_residual = 0;
    double fit = 0, transition = 0, position = 0; // local lengths
    double conversion = 0, dash = 0, writing = 0, remaining = 0; // page micrometres
    uint32_t doublings = 0, retries = 0, refits = 0;
    double simplification = 0;
    // Optional anchor removal only. Always <= twice its first pass.
    uint64_t cleanup_intervals=0, first_check=0, blocked=0;
    unsigned cleanup_rounds=0, repartitions=0;
    uint64_t unprobed_edges = 0, splices = 0, revalidated = 0;
    uint64_t compared = 0, skipped = 0, unresolved = 0;
    Counts work;
    std::optional<Metrics> local, page;
    std::vector<Collapse> collapses;
    std::vector<size_t> filled_faces, unwitnessed_components;
    std::string stage, predicate;
    std::vector<SourceRef> involved;
    std::vector<Interval> last_bounds;
};

// The client owns both parts. Diagnostics survive failure, geometry never does.
template<class T> struct [[nodiscard]] Outcome { Result<T> result; Diagnostics diagnostics; };
} // namespace Proof::GK
#endif
