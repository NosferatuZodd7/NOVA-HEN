// SPDX-License-Identifier: GPL-3.0-or-later
// The Bridge protocol engine: sessions, hello, login state, seq/mac
// verification, rate limits, scope and capability gating, event fan-out.
// Transport-agnostic: anything implementing IConnection can drive it (the
// WebSocket server, or an in-process connection in tests).
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "nova_hen/bridge/auth.hpp"
#include "nova_hen/bridge/capabilities.hpp"
#include "nova_hen/bridge/event_broker.hpp"
#include "nova_hen/bridge/rate_limiter.hpp"
#include "nova_hen/bridge/remote_play.hpp"
#include "nova_hen/bridge/rpc.hpp"
#include "nova_hen/common/compatibility.hpp"
#include "nova_hen/common/config.hpp"
#include "nova_hen/common/diagnostics.hpp"
#include "nova_hen/common/jobs.hpp"
#include "nova_hen/common/profiles.hpp"
#include "nova_hen/services/disk_space.hpp"
#include "nova_hen/services/files.hpp"
#include "nova_hen/services/game_context.hpp"
#include "nova_hen/services/klog_relay.hpp"
#include "nova_hen/services/plugin_manager.hpp"
#include "nova_hen/services/telemetry.hpp"

namespace nova::hen::bridge {

inline constexpr const char* kBridgeVersion = NOVA_HEN_VERSION;  // published apps compare it with the manifest's
extern const char* const kBridgeRelease;  // "0.1.0-dev.3" or "0.1.0-local" (cmake/release.cmake); only informs
inline constexpr std::int64_t kPreLoginIdleMs = 30'000;  // PROTOCOL.md 1: pre-login idle timeout
inline constexpr std::int64_t kScreenAnswerMs = 2'000;  // PROTOCOL.md 10.7: how long a pairing waits for the console to take its code

// PROTOCOL.md 7: a job's `result` is shown only to sessions holding the scope of the method that started it.
bool may_see_job_result(const std::string& kind, ScopeSet scopes);

class IConnection {
public:
    virtual ~IConnection() = default;
    virtual void send_text(const std::string& text) = 0;
    virtual void close(std::uint16_t code, const std::string& reason) = 0;
    virtual std::string remote_address() const = 0;
};

struct BridgeDeps {
    const IClock& clock;
    Logger& log;
    EventBus& bus;
    ConfigStore& config;
    Platform& platform;
    JobManager& jobs;
    ProfileManager& profiles;
    PluginManager& plugins;
    TelemetryService& telemetry;
    DiagnosticsManager& diagnostics;
    GameContextService& games;
    CompatibilityReport compat;
    std::string data_dir;
    bool lan_enabled = false;  // effective value (config or command line)
    FilesService* files = nullptr;  // draft 1.2; null: files.read unsupported
    KlogRelay* klog = nullptr;      // draft 1.2; null: klog.read unsupported
    DiskSpaceService* disks = nullptr;  // draft 1.2; null: storage.space unsupported
    bool notify = false;            // draft 1.2 console.notify (config features.notify)
    bool screen_approval = false;   // draft 1.2 approval by on-screen code (config features.screen_approval)
    bool remote_play = false;       // draft 1.2 remoteplay.* (config features.remote_play)
};

struct Notification {
    std::string id;
    std::int64_t ts_ms = 0;
    std::string level;
    std::string title;
    std::string message;
    bool acknowledged = false;
};

class Bridge {
public:
    explicit Bridge(BridgeDeps deps);
    ~Bridge();
    Status init();  // loads the device registry

    std::uint64_t open(std::shared_ptr<IConnection> conn);  // sends the hello event
    void on_text(std::uint64_t conn_id, const std::string& text);
    void on_close(std::uint64_t conn_id);
    // Called by the transport about twice a second per connection, on that connection's thread:
    // ends an expired session (§4.3), closes a connection idle for 30 s before login (§1) and sends the answers that
    // were not ready at once (RpcContext::later). True while such an answer is awaited: call again in about 10 ms.
    bool tick(std::uint64_t conn_id);
    void close_all(std::uint16_t code, const std::string& reason);

    int connection_count() const;
    bool rng_ok() const { return rng_ok_; }  // false: pairing and login are refused
    AuthManager& auth() { return auth_; }
    CapabilityRegistry& capabilities() { return caps_; }
    RemotePlay& remote_play() { return remote_play_; }
    std::vector<Notification> notifications() const;

private:
    struct Session;
    friend void register_handlers(Bridge& b);
    std::shared_ptr<Session> find(std::uint64_t id) const;
    void send(Session& s, const nova::protocol::Response& r);
    // `later` is set when the answer waits for the console's screen; the returned response is then not used.
    nova::protocol::Response handle_auth(Session& s, const nova::protocol::Request& req, decltype(RpcContext::later)& later);
    nlohmann::json update_subscriptions(std::uint64_t conn_id, const std::vector<std::string>& patterns, bool add);
    nlohmann::json sessions_json(std::uint64_t only_conn) const;  // 0 = all
    void deliver(const BusEvent& ev);
    void close_device(const std::string& device_id);  // id-null UNAUTHENTICATED, then 1008 "revoked"
    bool send_ready(Session& s);  // answers of RpcContext::later, without s.mu held; true while some are awaited
    void end_expired(Session& s, const std::optional<std::string>& request_id);  // §4.3, without s.mu held
    void add_notification(const std::string& level, const std::string& title, const std::string& message);
    nlohmann::json console_notify(const RpcContext& ctx, const std::string& text);  // draft 1.2 §10.3
    nlohmann::json discovery_probe(const RpcContext& ctx);                           // draft 1.2 §10.5
    decltype(RpcContext::later) remote_play_begin(const RpcContext& ctx);            // draft 1.2 §10.8

    BridgeDeps d_;
    AuthManager auth_;
    RemotePlay remote_play_;  // before caps_, which asks it what is supported
    CapabilityRegistry caps_;
    EventBroker broker_;
    std::mutex deliver_mu_;  // numbering and sending of one event are atomic, so every connection sees seq increase
    FailedLoginLimiter login_limiter_;
    RpcDispatcher rpc_;
    std::int64_t started_mono_;
    int bus_sub_ = 0;
    mutable std::mutex mu_;
    std::map<std::uint64_t, std::shared_ptr<Session>> sessions_;
    std::uint64_t next_conn_ = 1;
    mutable std::mutex notes_mu_;
    std::vector<Notification> notes_;
    std::uint64_t next_note_ = 1;
    // console.notify calls by device id. Not per session or pairing, so that neither a reconnection nor a new pairing
    // resets it. Guarded by notes_mu_.
    WindowLimiter notices_{nova::protocol::kMaxNoticesPerDevice, nova::protocol::kMaxNoticesPerConsole, nova::protocol::kNoticeWindowMs};
    std::map<std::string, std::int64_t> probes_;                 // device id -> last discovery.probe (mono ms), guarded by notes_mu_
    std::atomic<bool> rng_ok_{false};
};

void register_handlers(Bridge& b);

}  // namespace nova::hen::bridge
