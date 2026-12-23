// SPDX-License-Identifier: GPL-2.0-or-later
#include "work-limits.h"
#include <algorithm>
#include <limits>

namespace Proof::GK {
namespace {
Result<bool> exhausted(char const *what) { return Result<bool>::failure(Status::LimitExceeded, what); }
}

Result<bool> Work::poll() const
{
    if (token.cancelled()) return Result<bool>::failure(Status::Cancelled, "kernel cancelled");
    return Result<bool>::success(true);
}

Result<bool> Work::charge(Cost kind, uint64_t n)
{
    if (auto check = poll(); !check) return check;
    auto add = [n](uint64_t &count, uint64_t cap, char const *name) {
        if (n > cap - count) return exhausted(name);
        count += n;
        return Result<bool>::success(true);
    };
    switch (kind) {
        case Cost::Pair:      return add(used.pairs, limits.pairs, "pair tests");
        case Cost::Edge:      return add(used.edges, limits.edges, "edges");
        case Cost::Candidate: return add(used.candidates, limits.candidates, "candidate visits");
        case Cost::Interval:  return add(used.intervals, limits.intervals, "interval iterations");
        case Cost::Root:      return add(used.roots, limits.roots, "root work");
        case Cost::Cut:       return add(used.cuts, limits.cuts, "propagated cuts");
        case Cost::Map:       return add(used.maps, limits.maps, "maps");
        case Cost::Probe:     return add(used.probes, limits.probes, "probes");
        case Cost::Closure:   return add(used.closure, limits.closure, "closure work");
    }
    return Result<bool>::failure(Status::InvalidInput, "invalid cost");
}

Result<bool> Work::reserve(uint64_t n, size_t size, bool output)
{
    if (auto check = poll(); !check) return check;
    if (size && n > std::numeric_limits<size_t>::max() / size) return exhausted("allocation size");
    auto bytes = n * size;
    if (bytes > limits.bytes - used.bytes) return exhausted("allocation bytes");
    if (output && bytes > limits.output_bytes - used.output_bytes) return exhausted("output bytes");
    used.bytes += bytes;
    if (output) used.output_bytes += bytes;
    return Result<bool>::success(true);
}

Result<bool> Work::depth(uint32_t level)
{
    if (auto check = poll(); !check) return check;
    if (level > limits.depth) return exhausted("subdivision depth");
    used.peak_depth = std::max(level, used.peak_depth);
    return Result<bool>::success(true);
}

Result<bool> Work::queue(uint64_t pending)
{
    if (auto check = poll(); !check) return check;
    if (pending > limits.queue) return exhausted("pending queue");
    used.peak_queue = std::max(pending, used.peak_queue);
    return Result<bool>::success(true);
}
} // namespace Proof::GK
