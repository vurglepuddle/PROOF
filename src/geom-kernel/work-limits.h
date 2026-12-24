// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_WORK_LIMITS_H
#define PROOF_GK_WORK_LIMITS_H
#include "status.h"
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace Proof::GK {

// Caller owns this token for the whole synchronous call, including worker joins.
// Other threads may cancel. Never reset a token or use a deadline as a predicate.
class CancelToken {
public:
    void cancel() noexcept { _requested.store(true, std::memory_order_relaxed); }
    bool cancelled() const noexcept { return _requested.load(std::memory_order_relaxed); }
private:
    std::atomic<bool> _requested{false};
};

// Copyable ceilings. Zero disables the corresponding work, not the limit.
struct Limits {
    uint64_t pairs = 400'000'000, edges = 8'000'000, bytes = 2ull << 30;
    uint64_t candidates = 400'000'000, intervals = 400'000'000, roots = 40'000'000;
    uint64_t cuts = 8'000'000, maps = 16'000'000, probes = 400'000'000;
    uint64_t queue = 8'000'000, output_bytes = 2ull << 30;
    uint32_t depth = 64, probe_edges = 4096;
    bool full_samples=false; // use the full diagnostic ceiling even in live commands
    bool fresh_validation=false; // audit unchanged simplifications with a global rebuild
    uint64_t closure=40'000'000;
};

// Value snapshot for diagnostics. Bytes count all reservations, even after release.
// Each depth is the maximum on a single side, never the sum of both depths.
struct Counts {
    uint64_t pairs = 0, edges = 0, bytes = 0, candidates = 0, intervals = 0, roots = 0;
    uint64_t cuts = 0, maps = 0, probes = 0, output_bytes = 0, peak_queue = 0;
    uint32_t peak_depth = 0;
    uint64_t closure=0;
};

enum class Cost { Pair, Edge, Candidate, Interval, Root, Cut, Map, Probe, Closure };

// A call owns one non-copyable ledger across retries. The token must outlive it.
// Charge before doing work. Failed charges never wrap or partially debit a count.
class Work {
public:
    Work(Limits limits, CancelToken const &token) : limits(limits), token(token) {}
    Work(Limits, CancelToken &&) = delete;
    Work(Work const &) = delete;
    Work &operator=(Work const &) = delete;

    Result<bool> poll() const;
    bool running() const noexcept { return !token.cancelled(); }
    // One unit on hot paths. On failure no debit was made. Call charge
    // once for the named failure (cancellation is sticky).
    template<Cost kind> bool tick() noexcept {
        static_assert(kind==Cost::Pair || kind==Cost::Candidate || kind==Cost::Interval);
        if (!running()) return false;
        auto debit=[](uint64_t &used,uint64_t limit) {
            if (used>=limit) return false;
            ++used;
            return true;
        };
        if constexpr (kind==Cost::Pair) return debit(used.pairs,limits.pairs);
        if constexpr (kind==Cost::Interval) return debit(used.intervals,interval_end);
        if constexpr (kind==Cost::Candidate) return debit(used.candidates,limits.candidates);
        return false;
    }
    Result<bool> charge(Cost, uint64_t count = 1);
    Result<bool> reserve(uint64_t count, size_t element_size, bool output = false);
    Result<bool> depth(uint32_t level);
    Result<bool> queue(uint64_t pending);
    Counts const &counts() const { return used; }
    Limits const limits;
    // A nested speculative check may borrow less than the remaining
    // allowance. It still consumes the caller's single ledger.
    struct Window {
        Work &w;
        uint64_t start=w.used.intervals, end=w.interval_end;
        uint64_t spent() const { return w.used.intervals-start; }
        void repeat_once() const {
            if (spent()<end-w.used.intervals) w.interval_end=w.used.intervals+spent();
        }
        ~Window() { w.interval_end=end; }
    };
    // Index evidence on the failing attempt only. Never infer dependency
    // by parsing the diagnostic text. Reset before constructing an attempt.
    struct Site {
        size_t source=SIZE_MAX,part=SIZE_MAX,other=SIZE_MAX;
        size_t vertex=SIZE_MAX,neighbour=SIZE_MAX;
        bool order=false,constant=false;
    } site;

private:
    CancelToken const &token;
    Counts used;
    uint64_t interval_end=limits.intervals;
};
} // namespace Proof::GK
#endif
