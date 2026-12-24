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
    // Draft 1.2: opt-in scopes (READ_FILES) need no approval but are granted only when named.
    ScopeSet allowed = P::default_scopes(kind).unite(P::opt_in_scopes());
    if (console_approved) allowed = allowed.unite(P::privileged_scopes());
    return requested.intersect(allowed);  // never more than requested (§4.1); the caller resolves "absent" to the default
}

bool PermissionManager::allowed(ScopeSet session, const std::string& method) {
    const P::MethodInfo* m = P::find_method(method);
    return m && (!m->scope || session.has(*m->scope));
}

AuthManager::AuthManager(std::string devices_path, INotifier& notifier, const IClock& clock, Logger& log,
                         Config::Security limits, bool screen_approval)
    : path_(std::move(devices_path)), notifier_(notifier), clock_(clock), log_(log), limits_(limits),
      screen_approval_(screen_approval && notifier.has_screen()),
      toast_log_(std::make_shared<ToastLog>()) {
    toast_log_->log = &log;
}

AuthManager::~AuthManager() {
    std::lock_guard<std::mutex> lk(toast_log_->mu);
    toast_log_->log = nullptr;
}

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

void AuthManager::drop_pending_locked() {
    if (pending_) *pending_->open = false;
    pending_.reset();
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

std::optional<ErrorInfo> AuthManager::start_pending(Pending& p, const std::string& remote, bool on_screen) {
    std::lock_guard<std::mutex> lk(mu_);
    const std::int64_t now = clock_.mono_ms();
    if (pending_ && pending_->pairing_id == p.pairing_id) drop_pending_locked();  // begins again with another code
    if (pending_ && pending_->expires_mono > now)
        return ErrorInfo::make(P::ErrorCode::Conflict, "another pairing is pending", {{"retry_after_ms", pending_->expires_mono - now}});
    if (on_screen)
        if (const std::int64_t wait = screen_codes_.take(remote, now))
            return ErrorInfo::make(P::ErrorCode::RateLimited, "too many pairing codes on the screen", {{"retry_after_ms", wait}});
    p.pairing_id = "p-" + P::random_hex(12);
    p.code = P::generate_pairing_code();
    p.expires_mono = now + limits_.pairing_ttl_s * 1000LL;
    p.open = std::make_shared<std::atomic<bool>>(true);
    drop_pending_locked();  // an expired one
    pending_ = p;
    return std::nullopt;
}

AuthResult<PairBegin> AuthManager::pair_begin(std::uint64_t conn_id, const std::string& remote, const std::string& client_name,
                                              ClientKind kind, ScopeSet requested, const std::string& client_nonce) {
    AuthResult<PairBegin> failed;
    Pending p;
    p.client_name = P::display_safe(client_name);  // §4.2: untrusted; shown, logged and stored cleaned
    if (p.client_name.empty())
        return fail<PairBegin>(P::ErrorCode::InvalidRequest, "params.client_name has no displayable character");
    p.client_nonce = client_nonce;
    p.kind = kind;
    p.requested = requested;
    p.conn_id = conn_id;
    const ScopeSet privileged = requested.intersect(P::privileged_scopes());
    p.approves = screen_approval_ && !privileged.empty();
    if (auto e = start_pending(p, remote, p.approves)) return failed.error = *e, failed;
    // The clock outlives the runtime (static default, or the caller's).
    auto still_pending = [&] { return [open = p.open, clock = &clock_, until = p.expires_mono] { return open->load() && clock->mono_ms() < until; }; };
    // Its outcome is logged without the code or the client name.
    auto toast_report = [&] {
        return [tl = toast_log_, id = p.pairing_id](const std::string& outcome) {
            std::lock_guard<std::mutex> lk(tl->mu);
            if (tl->log) tl->log->log(LogLevel::Info, "auth", "pairing toast: " + outcome, id);
        };
    };
    if (!p.approves) {
        if (Status shown = notifier_.show_pairing_code(p.client_name, p.code)) {
            log_.log(LogLevel::Info, "auth", "pairing started for client '" + p.client_name + "'", p.pairing_id);
            bool toast;
            {
                std::lock_guard<std::mutex> lk(mu_);
                toast = screen_codes_.take(remote, clock_.mono_ms()) == 0;
            }
            // Shown only while this pairing is pending: closed once used, cancelled or replaced, or at expiry.
            if (toast) notifier_.toast_pairing_code(p.client_name, p.code, still_pending(), toast_report());
            else toast_report()("skipped (too many codes on the screen)");
            return okr(PairBegin{p.pairing_id, limits_.pairing_ttl_s * 1000LL, nullptr});
        } else if (!notifier_.has_screen()) {
            cancel_pairing(p.pairing_id);
            return fail<PairBegin>(P::ErrorCode::CapabilityUnavailable, "no local output channel for the pairing code: " + shown.message());
        }
        // §10.7: nobody reads the output. A new code, since part of the first may have been written there.
        if (auto e = start_pending(p, remote, true)) return failed.error = *e, failed;
    }
    auto screen = std::make_shared<std::atomic<int>>(0);
    if (!notifier_.show_code_on_screen(p.client_name, p.code, p.approves ? privileged.to_strings() : std::vector<std::string>{},
                                       still_pending(), toast_report(), [screen](bool shown) { *screen = shown ? 1 : -1; })) {
        cancel_pairing(p.pairing_id);
        return fail<PairBegin>(P::ErrorCode::CapabilityUnavailable, "the screen cannot show the code now; retry");
    }
    log_.log(LogLevel::Info, "auth", "pairing started for client '" + p.client_name + "', code on the screen only", p.pairing_id);
    return okr(PairBegin{p.pairing_id, limits_.pairing_ttl_s * 1000LL, screen});
}

AuthResult<PairComplete> AuthManager::pair_complete(std::uint64_t conn_id, const std::string& pairing_id,
                                                    const std::string& proof) {
    Pending p;
    {
        std::lock_guard<std::mutex> lk(mu_);
        const std::int64_t now = clock_.mono_ms();
        if (pending_ && pending_->expires_mono <= now) drop_pending_locked();
        if (!pending_ || pending_->pairing_id != pairing_id || pending_->conn_id != conn_id)
            return fail<PairComplete>(P::ErrorCode::NotFound, "no such pending pairing (expired or cancelled)");
        const std::string expected = P::pairing_proof(pending_->code, pairing_id, pending_->client_nonce);
        if (!P::constant_time_equal(expected, proof)) {
            int left = limits_.pairing_max_attempts - ++pending_->attempts;
            if (left <= 0) drop_pending_locked();
            log_.log(LogLevel::Warn, "auth", "pairing proof rejected", pairing_id);
            return fail<PairComplete>(P::ErrorCode::Unauthenticated, left > 0 ? "wrong pairing proof" : "pairing cancelled after too many attempts",
                                      {{"attempts_left", std::max(left, 0)}});
        }
        p = *pending_;
        drop_pending_locked();  // single use
    }
    // Code verified: only now may the console be asked about privileged scopes.
    bool approved = p.approves;  // §10.4; a code on the screen because the output is closed (§10.7) approves nothing
    if (!approved && !p.requested.intersect(P::privileged_scopes()).empty()) {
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
    std::int64_t ttl_ms = limits_.session_ttl_s * 1000LL;
#ifdef NOVA_HEN_HOST_ONLY
    if (session_ttl_ms_override_ > 0) ttl_ms = session_ttl_ms_override_;
#endif
    return okr(LoginOk{device_id, it->second.client_name, it->second.kind, it->second.scopes, *key, ttl_ms});
}

void AuthManager::connection_closed(std::uint64_t conn_id) {
    std::lock_guard<std::mutex> lk(mu_);
    if (pending_ && pending_->conn_id == conn_id) drop_pending_locked();
}

void AuthManager::cancel_pairing(const std::string& pairing_id) {
    std::lock_guard<std::mutex> lk(mu_);
    if (pending_ && pending_->pairing_id == pairing_id) drop_pending_locked();
}

bool AuthManager::pairing_pending_on(std::uint64_t conn_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    return pending_ && pending_->conn_id == conn_id && pending_->expires_mono > clock_.mono_ms();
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
