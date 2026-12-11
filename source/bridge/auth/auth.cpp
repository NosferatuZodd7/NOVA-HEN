// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/auth.hpp"

#include <nova/protocol/auth.hpp>
#include <nova/protocol/methods.hpp>

#include "nova_hen/common/fs.hpp"

using nlohmann::json;
namespace P = nova::protocol;

namespace nova::hen::bridge {

namespace {
template <class T>
AuthResult<T> fail(P::ErrorCode c, std::string msg, json details = json::object()) {
    AuthResult<T> r;
    r.error = ErrorInfo::make(c, std::move(msg), std::move(details));
    return r;
}
template <class T>
AuthResult<T> okr(T v) {
    AuthResult<T> r;
    r.value = std::move(v);
    return r;
}
}  // namespace

ScopeSet PermissionManager::grant(ClientKind kind, ScopeSet requested, bool console_approved) {
    ScopeSet allowed = P::default_scopes(kind);
    if (console_approved) allowed = allowed.unite(P::privileged_scopes());
    return requested.empty() ? P::default_scopes(kind) : requested.intersect(allowed);
}

bool PermissionManager::allowed(ScopeSet session, const std::string& method) {
    const P::MethodInfo* m = P::find_method(method);
    return m && (!m->scope || session.has(*m->scope));
}

AuthManager::AuthManager(std::string devices_path, INotifier& notifier, const IClock& clock, Logger& log,
                         Config::Security limits)
    : path_(std::move(devices_path)), notifier_(notifier), clock_(clock), log_(log), limits_(limits) {}

Status AuthManager::load() {
    auto text = read_file(path_);
    if (!text) return ok_status();  // no devices paired yet
    json j = json::parse(text.value(), nullptr, false);
    if (j.is_discarded() || !j.contains("devices") || !j["devices"].is_array())
        return Status::backend_error("device registry is corrupt; refusing to guess");
    std::lock_guard<std::mutex> lk(mu_);
    devices_.clear();
    for (const json& e : j["devices"]) {
        Device d;
        d.device_id = e.value("device_id", "");
        d.client_name = e.value("client_name", "");
        d.kind = P::client_kind_from_string(e.value("client_kind", "tv")).value_or(ClientKind::Tv);
        d.scopes = ScopeSet(e.value("scopes", 0u));
        d.secret_hex = e.value("secret", "");
        d.created_ms = e.value("created_ms", std::int64_t{0});
        d.last_seen_ms = e.value("last_seen_ms", std::int64_t{0});
        d.revoked = e.value("revoked", false);
        if (d.device_id.empty() || !P::is_lower_hex(d.secret_hex, 64)) continue;
        devices_[d.device_id] = d;
    }
    return ok_status();
}

Status AuthManager::persist_locked() {
    json arr = json::array();
    for (auto& [id, d] : devices_)
        arr.push_back({{"device_id", d.device_id},
                       {"client_name", d.client_name},
                       {"client_kind", std::string(P::to_string(d.kind))},
                       {"scopes", d.scopes.bits()},
                       {"secret", d.secret_hex},
                       {"created_ms", d.created_ms},
                       {"last_seen_ms", d.last_seen_ms},
                       {"revoked", d.revoked}});
    // 0600: the registry holds device secrets.
    return write_file_atomic(path_, json{{"version", 1}, {"devices", arr}}.dump(2), true);
}

AuthResult<PairBegin> AuthManager::pair_begin(std::uint64_t conn_id, const std::string& client_name, ClientKind kind,
                                              ScopeSet requested, const std::string& client_nonce) {
    Pending p;
    {
        std::lock_guard<std::mutex> lk(mu_);
        const std::int64_t now = clock_.mono_ms();
        if (pending_ && pending_->expires_mono > now)
            return fail<PairBegin>(P::ErrorCode::Conflict, "another pairing is pending");
        p.pairing_id = "p-" + P::random_hex(12);
        p.code = P::generate_pairing_code();
        p.client_nonce = client_nonce;
        p.client_name = client_name;
        p.kind = kind;
        p.requested = requested;
        p.conn_id = conn_id;
        p.expires_mono = now + limits_.pairing_ttl_s * 1000LL;
        pending_ = p;
    }
    Status shown = notifier_.show_pairing_code(client_name, p.code);
    if (!shown) {
        std::lock_guard<std::mutex> lk(mu_);
        pending_.reset();
        return fail<PairBegin>(P::ErrorCode::CapabilityUnavailable, "console cannot display a pairing code");
    }
    log_.log(LogLevel::Info, "auth", "pairing started for client '" + client_name + "'", p.pairing_id);
    return okr(PairBegin{p.pairing_id, limits_.pairing_ttl_s * 1000LL});
}

AuthResult<PairComplete> AuthManager::pair_complete(std::uint64_t conn_id, const std::string& pairing_id,
                                                    const std::string& proof) {
    Pending p;
    {
        std::lock_guard<std::mutex> lk(mu_);
        const std::int64_t now = clock_.mono_ms();
        if (pending_ && pending_->expires_mono <= now) pending_.reset();
        if (!pending_ || pending_->pairing_id != pairing_id || pending_->conn_id != conn_id)
            return fail<PairComplete>(P::ErrorCode::NotFound, "no such pending pairing (expired or cancelled)");
        const std::string expected = P::pairing_proof(pending_->code, pairing_id, pending_->client_nonce);
        if (!P::constant_time_equal(expected, proof)) {
            int left = limits_.pairing_max_attempts - ++pending_->attempts;
            if (left <= 0) pending_.reset();
            log_.log(LogLevel::Warn, "auth", "pairing proof rejected", pairing_id);
            return fail<PairComplete>(P::ErrorCode::Unauthenticated, left > 0 ? "wrong pairing proof" : "pairing cancelled after too many attempts",
                                      {{"attempts_left", std::max(left, 0)}});
        }
        p = *pending_;
        pending_.reset();
    }
    // Code verified: only now may the console be asked about privileged scopes.
    bool approved = false;
    if (!p.requested.intersect(P::privileged_scopes()).empty()) {
        auto a = notifier_.confirm_elevated_scopes(p.client_name, p.requested.intersect(P::privileged_scopes()).to_strings());
        approved = a && a.value();
    }
    Device d;
    d.device_id = "d-" + P::random_hex(12);
    d.client_name = p.client_name;
    d.kind = p.kind;
    d.scopes = PermissionManager::grant(p.kind, p.requested, approved);
    d.secret_hex = P::generate_device_secret();
    d.created_ms = d.last_seen_ms = clock_.wall_ms();
    {
        std::lock_guard<std::mutex> lk(mu_);
        devices_[d.device_id] = d;
        Status s = persist_locked();
        if (!s) {
            devices_.erase(d.device_id);
            return fail<PairComplete>(P::ErrorCode::BackendError, "cannot persist device registry");
        }
    }
    log_.log(LogLevel::Info, "auth", "device paired: " + d.device_id + " ('" + d.client_name + "')", pairing_id);
    return okr(PairComplete{d.device_id, d.secret_hex, d.scopes});
}

AuthResult<LoginOk> AuthManager::login(const std::string& device_id, const std::string& server_nonce,
                                       const std::string& client_nonce, const std::string& proof) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = devices_.find(device_id);
    // Same answer for unknown, revoked and wrong proof: no device enumeration.
    if (it == devices_.end() || it->second.revoked)
        return fail<LoginOk>(P::ErrorCode::Unauthenticated, "login failed");
    auto expected = P::login_proof(it->second.secret_hex, server_nonce, client_nonce);
    if (!expected || !P::constant_time_equal(*expected, proof))
        return fail<LoginOk>(P::ErrorCode::Unauthenticated, "login failed");
    auto key = P::derive_session_key(it->second.secret_hex, server_nonce, client_nonce);
    if (!key) return fail<LoginOk>(P::ErrorCode::Internal, "session key derivation failed");
    it->second.last_seen_ms = clock_.wall_ms();
    (void)persist_locked();
    return okr(LoginOk{device_id, it->second.client_name, it->second.kind, it->second.scopes, *key,
                       limits_.session_ttl_s * 1000LL});
}

void AuthManager::connection_closed(std::uint64_t conn_id) {
    std::lock_guard<std::mutex> lk(mu_);
    if (pending_ && pending_->conn_id == conn_id) pending_.reset();
}

std::vector<Device> AuthManager::devices() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Device> out;
    for (auto& [id, d] : devices_) out.push_back(d);
    return out;
}

bool AuthManager::is_active(const std::string& device_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = devices_.find(device_id);
    return it != devices_.end() && !it->second.revoked;
}

bool AuthManager::revoke(const std::string& device_id, bool notify) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = devices_.find(device_id);
        if (it == devices_.end()) return false;
        it->second.revoked = true;
        (void)persist_locked();
    }
    log_.log(LogLevel::Info, "auth", "device revoked: " + device_id);
    if (notify && on_revoked_) on_revoked_(device_id);
    return true;
}

}  // namespace nova::hen::bridge
