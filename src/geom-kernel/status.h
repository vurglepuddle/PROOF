// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_STATUS_H
#define PROOF_GK_STATUS_H
#include <optional>
#include <string>
#include <utility>

namespace Proof::GK {
enum class Status { Ok, OkEmpty, Cancelled, LimitExceeded, Unsupported, InvalidInput, NumericalFailure };
// An owned answer. Read value only after checking success. OkEmpty carries a
// complete empty value too. Do not change the status or publish partial output.
template <typename T> struct [[nodiscard]] Result {
    Status status;
    std::optional<T> value;
    std::string detail;
    explicit operator bool() const {
        return (status == Status::Ok || status == Status::OkEmpty) && value.has_value();
    }
    static Result success(T v) { return {Status::Ok, std::move(v), {}}; }
    static Result empty(T v) { return {Status::OkEmpty, std::move(v), {}}; }
    static Result failure(Status s, std::string message) {
        if (s == Status::Ok || s == Status::OkEmpty)
            return {Status::InvalidInput, std::nullopt, "invalid failure status"};
        return {s, std::nullopt, std::move(message)};
    }
private:
    Result(Status s, std::optional<T> v, std::string message)
        : status(s), value(std::move(v)), detail(std::move(message)) {}
};
} // namespace Proof::GK
#endif
