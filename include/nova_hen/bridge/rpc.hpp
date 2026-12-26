// SPDX-License-Identifier: GPL-3.0-or-later
// RpcDispatcher: method table, parameter validation and error mapping. Knows
// nothing about sockets or sessions beyond the RpcContext it is handed.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>
#include <nova/protocol/envelope.hpp>
#include <nova/protocol/scopes.hpp>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen::bridge {

using nova::protocol::ErrorCode;
using nova::protocol::ErrorInfo;

struct RpcError : std::runtime_error {
    explicit RpcError(ErrorInfo e) : std::runtime_error(e.message), info(std::move(e)) {}
    RpcError(ErrorCode c, std::string msg, nlohmann::json details = nlohmann::json::object())
        : RpcError(ErrorInfo::make(c, std::move(msg), std::move(details))) {}
    ErrorInfo info;
};

// Outcome -> protocol error: Unsupported -> CAPABILITY_UNSUPPORTED, Unavailable ->
// CAPABILITY_UNAVAILABLE, PermissionDenied -> PERMISSION_DENIED, BackendError -> BACKEND_ERROR, NotFound -> NOT_FOUND.
ErrorInfo to_error(OutcomeCode code, const std::string& message);
template <class T>
T unwrap(Outcome<T> o) {
    if (!o) throw RpcError(to_error(o.code(), o.message()));
    return std::move(o.value());
}

struct RpcContext {
    std::uint64_t conn_id = 0;
    bool authenticated = false;
    std::string device_id;
    nova::protocol::ScopeSet scopes;
    std::string remote_address;
    std::string server_nonce;
    const nova::protocol::Request* request = nullptr;
    std::function<void()> after_send;  // runs once the response has been sent
    // Set by a handler that has no answer yet (its return value is dropped): Bridge::tick asks again until this gives
    // one, on the connection's thread. Must not block. May throw RpcError, for an error with details.
    std::function<std::optional<Outcome<nlohmann::json>>()> later;
};

// Typed accessors over request params; throw INVALID_REQUEST on violations.
class Params {
public:
    explicit Params(const nlohmann::json& p);
    std::string str(const char* key, std::size_t max_len = 256) const;  // required, non-empty
    std::optional<std::string> opt_str(const char* key, std::size_t max_len = 256) const;
    bool boolean(const char* key) const;
    std::size_t limit(std::size_t def = 50) const;  // "limit" in 1..200
    std::vector<std::string> str_array(const char* key, std::size_t max_items, std::size_t max_len, bool required) const;
    [[noreturn]] static void invalid(const std::string& why);
    const nlohmann::json& raw() const { return p_; }

private:
    const nlohmann::json& p_;
};

class RpcDispatcher {
public:
    using Handler = std::function<nlohmann::json(RpcContext&, const Params&)>;
    void add(const std::string& method, Handler h);
    bool has(const std::string& method) const { return handlers_.count(method) != 0; }
    // Runs the handler and maps every failure to a protocol error response.
    nova::protocol::Response dispatch(RpcContext& ctx) const;

private:
    std::map<std::string, Handler> handlers_;
};

}  // namespace nova::hen::bridge
