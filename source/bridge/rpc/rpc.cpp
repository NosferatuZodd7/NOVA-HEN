// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/rpc.hpp"

#include <nova/protocol/version.hpp>

using nlohmann::json;

namespace nova::hen::bridge {

ErrorInfo to_error(OutcomeCode code, const std::string& message) {
    switch (code) {
        case OutcomeCode::Unsupported: return ErrorInfo::make(ErrorCode::CapabilityUnsupported, message);
        case OutcomeCode::Unavailable: return ErrorInfo::make(ErrorCode::CapabilityUnavailable, message);
        case OutcomeCode::PermissionDenied: return ErrorInfo::make(ErrorCode::PermissionDenied, message);
        case OutcomeCode::BackendError: return ErrorInfo::make(ErrorCode::BackendError, message);
        case OutcomeCode::NotFound: return ErrorInfo::make(ErrorCode::NotFound, message);
        case OutcomeCode::Ok: break;
    }
    return ErrorInfo::make(ErrorCode::Internal, "ok outcome mapped to error");
}

Params::Params(const json& p) : p_(p) {}

void Params::invalid(const std::string& why) { throw RpcError(ErrorCode::InvalidRequest, why); }

std::optional<std::string> Params::opt_str(const char* key, std::size_t max_len) const {
    auto it = p_.find(key);
    if (it == p_.end() || it->is_null()) return std::nullopt;
    // §2: lengths count Unicode code points (the transport already rejected invalid UTF-8).
    if (!it->is_string() || it->get<std::string>().empty() || nova::protocol::utf8_length(it->get<std::string>()) > max_len)
        invalid(std::string("params.") + key + " must be a string of 1.." + std::to_string(max_len) + " code points");
    return it->get<std::string>();
}

std::string Params::str(const char* key, std::size_t max_len) const {
    auto v = opt_str(key, max_len);
    if (!v) invalid(std::string("params.") + key + " is required");
    return *v;
}

bool Params::boolean(const char* key) const {
    auto it = p_.find(key);
    if (it == p_.end() || !it->is_boolean()) invalid(std::string("params.") + key + " must be a boolean");
    return it->get<bool>();
}

std::size_t Params::limit(std::size_t def) const {
    auto it = p_.find("limit");
    if (it == p_.end() || it->is_null()) return def;
    if (!it->is_number_integer() || it->get<long long>() < 1 ||
        it->get<long long>() > static_cast<long long>(nova::protocol::kMaxPageLimit))
        invalid("params.limit must be an integer in 1..200");
    return it->get<std::size_t>();
}

std::vector<std::string> Params::str_array(const char* key, std::size_t max_items, std::size_t max_len, bool required) const {
    auto it = p_.find(key);
    if (it == p_.end() || it->is_null()) {
        if (required) invalid(std::string("params.") + key + " is required");
        return {};
    }
    if (!it->is_array() || it->size() > max_items) invalid(std::string("params.") + key + " must be an array (max " + std::to_string(max_items) + ")");
    std::vector<std::string> out;
    for (const json& e : *it) {
        if (!e.is_string() || e.get<std::string>().empty() || nova::protocol::utf8_length(e.get<std::string>()) > max_len)
            invalid(std::string("params.") + key + " items must be non-empty strings");
        out.push_back(e.get<std::string>());
    }
    return out;
}

void RpcDispatcher::add(const std::string& method, Handler h) { handlers_[method] = std::move(h); }

nova::protocol::Response RpcDispatcher::dispatch(RpcContext& ctx) const {
    using nova::protocol::Response;
    const auto& req = *ctx.request;
    auto it = handlers_.find(req.method);
    if (it == handlers_.end())
        return Response::failure(req.id, ErrorInfo::make(ErrorCode::MethodNotFound, "unknown method " + req.method));
    try {
        Params p(req.params);
        return Response::success(req.id, it->second(ctx, p));
    } catch (const RpcError& e) {
        return Response::failure(req.id, e.info);
    } catch (const std::exception&) {
        return Response::failure(req.id, ErrorInfo::make(ErrorCode::Internal, "internal error"));
    }
}

}  // namespace nova::hen::bridge
