// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_CHECKED_H
#define PROOF_GK_CHECKED_H
#include "work-limits.h"
#include <new>
#include <stdexcept>
#include <vector>

namespace Proof::GK::Detail {
// Unwind local scratch and unpublished records on any failed inner check.
// Public boundaries return Result and never expose a partial vector.
struct Failure { Status status; std::string detail; };
[[noreturn]] inline void fail(Status s,char const *why) { throw Failure{s,why}; }

template<class T> T take(Result<T> r)
{
    if (!r) throw Failure{r.status,std::move(r.detail)};
    return std::move(*r.value);
}

template<Cost kind> void step(Work &w)
{
    if (!w.tick<kind>()) take(w.charge(kind));
}
inline void poll(Work &w) { if (!w.running()) take(w.poll()); }

template<class F> auto checked(F f) -> Result<decltype(f())>
{
    using R=Result<decltype(f())>;
    try {
        return R::success(f());
    } catch (Failure const &e) {
        return R::failure(e.status,e.detail);
    } catch (std::bad_alloc const &) {
        return R::failure(Status::LimitExceeded,"kernel allocation");
    } catch (std::length_error const &) {
        return R::failure(Status::LimitExceeded,"container length");
    }
}

template<class T> void append(std::vector<T> &v,T value,Work &work)
{
    if (v.size()==v.capacity()) {
        if (v.size()>v.max_size()/2) fail(Status::LimitExceeded,"kernel capacity");
        auto size=v.empty()?1:2*v.size();
        take(work.reserve(size,sizeof(T)));
        v.reserve(size);
    }
    v.push_back(std::move(value));
}
} // namespace Proof::GK::Detail
#endif
