// SPDX-License-Identifier: GPL-3.0-or-later
// AuthManager: pairing (6-digit code shown on the console, 3 attempts, 120 s),
// persisted device registry, revocation and login proof verification.
// PermissionManager: scope grants per client kind and method scope checks.
#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <nova/protocol/crypto.hpp>
#include <nova/protocol/errors.hpp>
#include <nova/protocol/scopes.hpp>

#include "nova_hen/common/config.hpp"
#include "nova_hen/common/logging.hpp"
#include "nova_hen/core/clock.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen::bridge {

using nova::protocol::ClientKind;
using nova::protocol::ErrorInfo;
using nova::protocol::Scope;
using nova::protocol::ScopeSet;

struct Device {
    std::string device_id;
    std::string client_name;
    ClientKind kind = ClientKind::Tv;
    ScopeSet scopes;
    std::string secret_hex;  // never logged, never sent after pairing
    std::int64_t created_ms = 0;
    std::int64_t last_seen_ms = 0;
    bool revoked = false;
};

class PermissionManager {
public:
    // requested empty -> the kind's default. Privileged scopes (draft 1.2: also READ_KERNEL_LOG) are granted
    // only if `console_approved` (explicit approval on the console); opt-in scopes (READ_FILES) when named.
    static ScopeSet grant(ClientKind kind, ScopeSet requested, bool console_approved);
    static bool allowed(ScopeSet session, const std::string& method);
};

template <class T>
struct AuthResult {
    std::optional<T> value;
    ErrorInfo error;
    explicit operator bool() const { return value.has_value(); }
};

struct PairBegin {
    std::string pairing_id;
    std::int64_t expires_in_ms = 0;
    bool on_screen = false;  // draft 1.2 §10.4: the code went to the screen only (code_shown_on "screen")
};
struct PairComplete {
    std::string device_id;
    std::string device_secret;
    ScopeSet granted;
};
struct LoginOk {
    std::string device_id;
    std::string client_name;
    ClientKind kind = ClientKind::Tv;
    ScopeSet scopes;
    nova::protocol::Digest256 session_key{};
    std::int64_t session_ttl_ms = 0;
};

class AuthManager {
public:
    AuthManager(std::string devices_path, INotifier& notifier, const IClock& clock, Logger& log,
                Config::Security limits, bool screen_approval = false);
    ~AuthManager();
    Status load();  // device registry

    AuthResult<PairBegin> pair_begin(std::uint64_t conn_id, const std::string& client_name, ClientKind kind,
                                     ScopeSet requested, const std::string& client_nonce);
    AuthResult<PairComplete> pair_complete(std::uint64_t conn_id, const std::string& pairing_id, const std::string& proof);
    AuthResult<LoginOk> login(const std::string& device_id, const std::string& server_nonce,
                              const std::string& client_nonce, const std::string& proof);
    void connection_closed(std::uint64_t conn_id);  // drops a pending pairing owned by it
    bool pairing_pending_on(std::uint64_t conn_id) const;
#ifdef NOVA_HEN_HOST_ONLY
    void set_session_ttl_ms(std::int64_t ms) { session_ttl_ms_override_ = ms; }  // host test hook (conformance)
#endif

    std::vector<Device> devices() const;
    bool is_active(const std::string& device_id) const;
    // Revokes; with notify, on_revoked closes that device's connections at once.
    bool revoke(const std::string& device_id, bool notify = true);
    void set_on_revoked(std::function<void(const std::string&)> fn) { on_revoked_ = std::move(fn); }

private:
    struct Pending {
        std::string pairing_id, code, client_nonce, client_name;
        ClientKind kind = ClientKind::Tv;
        ScopeSet requested;
        std::uint64_t conn_id = 0;
        std::int64_t expires_mono = 0;
        int attempts = 0;
        bool on_screen = false;  // the code is the console-side approval of the privileged scopes requested
        std::shared_ptr<std::atomic<bool>> open;  // read by the on-screen toast; false once dropped
    };
    // The toast reports its outcome from its own thread, which can outlive this object: it logs only through this,
    // and ~AuthManager clears `log` first.
    struct ToastLog {
        std::mutex mu;
        Logger* log = nullptr;
    };
    void drop_pending_locked();
    Status persist_locked();

    std::string path_;
    INotifier& notifier_;
    const IClock& clock_;
    Logger& log_;
    Config::Security limits_;
    bool screen_approval_;  // draft 1.2 §10.4 (config features.screen_approval and a screen)
#ifdef NOVA_HEN_HOST_ONLY
    std::int64_t session_ttl_ms_override_ = 0;
#endif
    mutable std::mutex mu_;
    std::map<std::string, Device> devices_;
    std::optional<Pending> pending_;
    std::function<void(const std::string&)> on_revoked_;
    std::shared_ptr<ToastLog> toast_log_;
};

}  // namespace nova::hen::bridge
