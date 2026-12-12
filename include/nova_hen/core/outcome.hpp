// SPDX-License-Identifier: GPL-3.0-or-later
// Typed result of every provider/platform call. Never a bare bool, never fake success.
#pragma once

#include <optional>
#include <string>
#include <utility>

namespace nova::hen {

enum class OutcomeCode { Ok, Unsupported, Unavailable, PermissionDenied, BackendError, NotFound };

inline const char* to_string(OutcomeCode c) {
    switch (c) {
        case OutcomeCode::Ok: return "ok";
        case OutcomeCode::Unsupported: return "unsupported";
        case OutcomeCode::Unavailable: return "unavailable";
        case OutcomeCode::PermissionDenied: return "permission_denied";
        case OutcomeCode::BackendError: return "backend_error";
        case OutcomeCode::NotFound: return "not_found";
    }
    return "backend_error";
}

struct Unit {};

template <class T>
class Outcome {
public:
    static Outcome ok(T v) { return Outcome(OutcomeCode::Ok, std::move(v), {}); }
    static Outcome fail(OutcomeCode c, std::string msg) { return Outcome(c, std::nullopt, std::move(msg)); }
    static Outcome unsupported(std::string msg = "not supported by this provider") {
        return fail(OutcomeCode::Unsupported, std::move(msg));
    }
    static Outcome unavailable(std::string msg) { return fail(OutcomeCode::Unavailable, std::move(msg)); }
    static Outcome denied(std::string msg) { return fail(OutcomeCode::PermissionDenied, std::move(msg)); }
    static Outcome backend_error(std::string msg) { return fail(OutcomeCode::BackendError, std::move(msg)); }
    static Outcome not_found(std::string msg) { return fail(OutcomeCode::NotFound, std::move(msg)); }
    // Propagate a failure from another outcome type.
    template <class U>
    static Outcome from(const Outcome<U>& other) { return fail(other.code(), other.message()); }

    bool is_ok() const { return code_ == OutcomeCode::Ok; }
    explicit operator bool() const { return is_ok(); }
    OutcomeCode code() const { return code_; }
    const std::string& message() const { return message_; }
    const T& value() const { return *value_; }
    T& value() { return *value_; }

private:
    Outcome(OutcomeCode c, std::optional<T> v, std::string m)
        : code_(c), value_(std::move(v)), message_(std::move(m)) {}
    OutcomeCode code_;
    std::optional<T> value_;
    std::string message_;
};

using Status = Outcome<Unit>;
inline Status ok_status() { return Status::ok(Unit{}); }

}  // namespace nova::hen
