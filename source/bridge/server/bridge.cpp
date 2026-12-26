// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/bridge.hpp"
#include "nova_hen/common/bounds.hpp"

#include <algorithm>
#include <cstdio>

#include <nova/protocol/auth.hpp>
#include <nova/protocol/envelope.hpp>
#include <nova/protocol/methods.hpp>
#include <nova/protocol/version.hpp>
#include <nova/protocol/websocket.hpp>

using nlohmann::json;
namespace P = nova::protocol;

namespace nova::hen::bridge {

namespace {
// One whole string in the ELF, where tools/release/make-release.sh looks for it.
const char kReleaseMark[] = "bridge_release=" NOVA_HEN_ANNOUNCED;
}  // namespace
const char* const kBridgeRelease = kReleaseMark + sizeof("bridge_release=") - 1;

namespace {
const char* kNoRng = "secure random source unavailable: pairing and login are disabled until the NOVA Runtime restarts with one";
bool rng_works() {
    unsigned char b[32];
    return P::random_bytes(b, sizeof b);
}

bool past_deadline(const std::optional<std::uint32_t>& deadline_ms, std::int64_t elapsed_ms) {
    return deadline_ms && elapsed_ms > static_cast<std::int64_t>(*deadline_ms);
}
P::Response deadline_exceeded(const std::string& id) {
    return P::Response::failure(id, ErrorInfo::make(ErrorCode::DeadlineExceeded, "deadline passed"));
}
}  // namespace

struct Bridge::Session {
    std::uint64_t id = 0;
    std::shared_ptr<IConnection> conn;
    std::string remote;
    std::string server_nonce;
    std::atomic<int> in_flight{0};
    std::mutex mu;  // guards everything below
    bool authenticated = false;
    bool closed = false;
    bool expired = false;  // SESSION_EXPIRED was answered (and session.ended published); the next message closes
    std::string device_id, client_name;  // set by a successful login only
    std::int64_t login_wall = 0;
    ClientKind kind = ClientKind::Tv;
    ScopeSet scopes;
    P::Digest256 key{};
    std::uint64_t last_seq = 0;
    std::int64_t expires_mono = 0;
    std::int64_t idle_from = 0;  // before login: start of the 30 s idle period (§1)
    std::vector<std::string> subs;
    TokenBucket bucket;
    struct Waiting {
        std::string request_id;
        std::optional<std::uint32_t> deadline_ms;
        std::int64_t start;
        decltype(RpcContext::later) answer;
    };
    std::vector<Waiting> waiting;  // executed requests whose answer is not there yet
};

namespace {
// Draft 1.2: support and availability of these change at run time (drives, the klog service).
CapabilityRegistry::Live live_capabilities(const BridgeDeps& d, const RemotePlay& remote_play) {
    CapabilityRegistry::Live live;
    const auto approval = [off = !d.screen_approval](ProviderSupport s) {
        if (off && s.supported) s.limitations.push_back("features.screen_approval is off: on a console no app can get PAIR_REMOTE_PLAY");
        return s;
    };
    live["remoteplay.users"] = [r = &remote_play, approval] { return approval(r->users_support()); };
    live["remoteplay.register"] = [r = &remote_play, approval] { return approval(r->register_support()); };
    if (d.files) live["files.read"] = [f = d.files] { return f->support(); };
    if (d.klog) live["klog.read"] = [k = d.klog] { return k->support(); };
    if (d.platform.discovery) live["discovery.probe"] = [p = d.platform.discovery.get()] { return p->support(); };
    if (d.disks) live["storage.space"] = [s = d.disks] { return s->support(); };
    if (d.notify)
        live["console.notify"] = [n = d.platform.notifier.get()] {
            return ProviderSupport{n->has_screen(), true,
                                   {"draft 1.2: not released, needs hardware test",
                                    "plain toast \"NOVA (<client>): <text>\", without a client name that looks private; no delivery acknowledgement",
                                    "at most 3 notices per device and 6 per console in 60 s, one at a time",
                                    "a text that looks private (an address, an account, a path, a code) is refused"}};
        };
    return live;
}
}  // namespace

Bridge::Bridge(BridgeDeps deps)
    : d_(std::move(deps)),
      auth_(d_.data_dir + "/devices.json", *d_.platform.notifier, d_.clock, d_.log, d_.config.get().security, d_.screen_approval),
      remote_play_(d_.platform.remote_play, d_.remote_play, d_.clock, d_.log),
      caps_(d_.platform, live_capabilities(d_, remote_play_)),
      broker_(d_.clock),
      started_mono_(d_.clock.mono_ms()) {
    // Fail closed: without randomness no nonce, pairing code or device secret can be made.
    rng_ok_ = rng_works();
    if (!rng_ok_) d_.log.log(LogLevel::Error, "auth", kNoRng);
    auth_.set_on_revoked([this](const std::string& device_id) { close_device(device_id); });
    register_handlers(*this);
    bus_sub_ = d_.bus.subscribe("*", [this](const BusEvent& ev) {
        if (ev.name == "system.warning")
            add_notification("warning", ev.payload.value("title", "System warning"), ev.payload.value("message", ""));
        if (ev.name == "plugin.failed" && ev.payload.value("quarantined", false))
            add_notification("warning", "Plugin quarantined", "plugin " + ev.payload.value("id", "?") + " was quarantined after repeated load failures");
        deliver(ev);
    });
}

Bridge::~Bridge() { d_.bus.unsubscribe(bus_sub_); }

void Bridge::close_device(const std::string& device_id) {
    remote_play_.drop_device(device_id);
    std::vector<std::shared_ptr<Session>> victims;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : sessions_) victims.push_back(s);
    }
    for (auto& s : victims) {
        std::lock_guard<std::mutex> lk(s->mu);
        if (s->authenticated && s->device_id == device_id) {
            s->authenticated = false;
            // §4.2: an unsolicited id-null UNAUTHENTICATED, then the close.
            send(*s, P::Response::failure(std::nullopt, ErrorInfo::make(ErrorCode::Unauthenticated, "device revoked")));
            s->conn->close(P::ws::close_code::PolicyViolation, "revoked");
        }
    }
}

bool may_see_job_result(const std::string& kind, ScopeSet scopes) {
    // Job kinds are named after the method that starts them, except the diagnostics report.
    const P::MethodInfo* m = P::find_method(kind == "diagnostics.report" ? "diagnostics.getReport" : kind);
    return m && (!m->scope || scopes.has(*m->scope));
}

void Bridge::end_expired(Session& s, const std::optional<std::string>& request_id) {
    remote_play_.drop_session(s.id);
    send(s, P::Response::failure(request_id, ErrorInfo::make(ErrorCode::SessionExpired,
                                                             "session expired: log in again on a new connection")));
    d_.bus.publish(BusEvent{"session.ended", {{"session_id", "c" + std::to_string(s.id)}, {"device_id", s.device_id}}});
    s.conn->close(P::ws::close_code::PolicyViolation, "expired");
}

bool Bridge::send_ready(Session& s) {
    std::vector<P::Response> ready;
    bool more;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        const std::int64_t now = d_.clock.mono_ms();
        for (auto it = s.waiting.begin(); it != s.waiting.end();) {
            const bool late = past_deadline(it->deadline_ms, now - it->start);
            try {
                auto a = late ? std::nullopt : it->answer();
                if (!late && !a) {
                    ++it;
                    continue;
                }
                ready.push_back(late ? deadline_exceeded(it->request_id)
                                : *a ? P::Response::success(it->request_id, std::move(a->value()))
                                     : P::Response::failure(it->request_id, to_error(a->code(), a->message())));
            } catch (const RpcError& e) {
                ready.push_back(P::Response::failure(it->request_id, e.info));
            }
            it = s.waiting.erase(it);
        }
        more = !s.waiting.empty();
    }
    for (const auto& r : ready) send(s, r);
    return more;
}

bool Bridge::tick(std::uint64_t conn_id) {
    auto s = find(conn_id);
    if (!s) return false;
    remote_play_.tick();
    const std::int64_t now = d_.clock.mono_ms();
    std::unique_lock<std::mutex> lk(s->mu);
    if (s->closed || s->expired) return false;
    if (s->authenticated) {
        const bool live = now < s->expires_mono;
        if (!live) {
            s->authenticated = false;
            s->expired = true;
        }
        lk.unlock();
        if (live) return send_ready(*s);
        end_expired(*s, std::nullopt);  // unsolicited: id null
        return false;
    }
    if (!s->waiting.empty()) {  // auth.pair.begin, until the console's screen has taken the code
        s->idle_from = now;
        lk.unlock();
        return send_ready(*s);
    }
    if (auth_.pairing_pending_on(conn_id)) {
        s->idle_from = now;  // the 30 s start again when the pairing ends
        return false;
    }
    if (now - s->idle_from < kPreLoginIdleMs) return false;
    lk.unlock();
    s->conn->close(P::ws::close_code::PolicyViolation, "idle");
    return false;
}

Status Bridge::init() { return auth_.load(); }

std::shared_ptr<Bridge::Session> Bridge::find(std::uint64_t id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = sessions_.find(id);
    return it == sessions_.end() ? nullptr : it->second;
}

int Bridge::connection_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return static_cast<int>(sessions_.size());
}

std::uint64_t Bridge::open(std::shared_ptr<IConnection> conn) {
    auto s = std::make_shared<Session>();
    s->conn = std::move(conn);
    s->remote = s->conn->remote_address();
    try {
        s->server_nonce = P::generate_nonce();
    } catch (const std::exception&) {
        rng_ok_ = false;
        s->server_nonce.assign(32, '0');  // keeps the hello well-formed; never used, auth is refused
    }
    s->idle_from = d_.clock.mono_ms();
    {
        std::lock_guard<std::mutex> lk(mu_);
        s->id = next_conn_++;
        sessions_[s->id] = s;
    }
    auto hen = d_.platform.hen->info();
    {
        std::lock_guard<std::mutex> dl(deliver_mu_);
        P::Event hello = broker_.make(BusEvent{"hello",
                                               {{"server_nonce", s->server_nonce},
                                                {"bridge_version", kBridgeVersion},
                                                {"bridge_release", kBridgeRelease},
                                                {"protocol_versions", {std::string(P::kProtocolVersion)}},
                                                {"provider", hen ? hen.value().id : "unknown"}}});
        s->conn->send_text(P::encode(hello));
    }
    d_.log.log(LogLevel::Info, "bridge", "connection opened from " + s->remote, "c" + std::to_string(s->id));
    return s->id;
}

void Bridge::on_close(std::uint64_t conn_id) {
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = sessions_.find(conn_id);
        if (it == sessions_.end()) return;
        s = it->second;
        sessions_.erase(it);
    }
    auth_.connection_closed(conn_id);
    remote_play_.drop_session(conn_id);
    bool ended;
    std::string device;
    {
        std::lock_guard<std::mutex> lk(s->mu);
        device = s->device_id;
        ended = !device.empty() && !s->expired;  // also after a revocation or a replay close
        s->closed = true;
    }
    // Published from the connection's own thread, like session.started, so the two never swap.
    if (ended) d_.bus.publish(BusEvent{"session.ended", {{"session_id", "c" + std::to_string(conn_id)}, {"device_id", device}}});
    if (!device.empty()) d_.bus.publish(BusEvent{"device.disconnected", {{"device_id", device}}});
    d_.log.log(LogLevel::Info, "bridge", "connection closed", "c" + std::to_string(conn_id));
}

void Bridge::close_all(std::uint16_t code, const std::string& reason) {
    std::vector<std::shared_ptr<Session>> all;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : sessions_) all.push_back(s);
    }
    for (auto& s : all) s->conn->close(code, reason);
}

void Bridge::send(Session& s, const P::Response& r) { s.conn->send_text(P::encode(r)); }

void Bridge::deliver(const BusEvent& ev) {
    // Publishers run on several threads; without this a later seq could be sent first.
    std::lock_guard<std::mutex> dl(deliver_mu_);
    P::Event e = broker_.make(ev);
    const std::string text = P::encode(e);
    // §8: job.* without `result` for a subscriber that lacks the starting method's scope.
    std::string without_result;
    std::string job_kind;
    if (ev.name.rfind("job.", 0) == 0 && e.payload.is_object() && e.payload.contains("result")) {
        job_kind = e.payload.value("kind", "");
        e.payload.erase("result");
        without_result = P::encode(e);
    }
    std::vector<std::shared_ptr<Session>> all;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : sessions_) all.push_back(s);
    }
    const std::int64_t now = d_.clock.mono_ms();
    for (auto& s : all) {
        bool match = false;
        bool full = true;
        {
            std::lock_guard<std::mutex> lk(s->mu);
            if (!s->authenticated || now >= s->expires_mono || !s->scopes.has(Scope::ReadSystem)) continue;
            for (auto& p : s->subs) match = match || event_matches(p, ev.name);
            full = without_result.empty() || may_see_job_result(job_kind, s->scopes);
        }
        if (match) s->conn->send_text(full ? text : without_result);
    }
}

void Bridge::add_notification(const std::string& level, const std::string& title, const std::string& message) {
    std::lock_guard<std::mutex> lk(notes_mu_);
    // Appendix B: at most kMaxNotifications (oldest dropped first), each item within kMaxListItemBytes.
    notes_.push_back({"n-" + std::to_string(next_note_++), d_.clock.wall_ms(), level,
                      clip_utf8(P::display_safe(title), 128), clip_utf8(P::display_safe(message), 640), false});
    if (notes_.size() > kMaxNotifications) notes_.erase(notes_.begin());
}

// Draft 1.2 (nova-sdk PROTOCOL.md §10.3): params, then the device's and the console's limits, then one toast at a
// time. The text is in no error and no log (it is the app's, and may be personal); its length is logged.
json Bridge::console_notify(const RpcContext& ctx, const std::string& text) {
    auto s = find(ctx.conn_id);
    if (!s) throw RpcError(ErrorCode::Internal, "session gone");
    std::string client;
    {
        std::lock_guard<std::mutex> lk(s->mu);
        client = s->client_name;
    }
    auto shown = P::notice_text(client, text);
    if (!shown) throw RpcError(ErrorCode::InvalidRequest, "params.text has nothing displayable or looks private (PROTOCOL.md 10.3)");
    std::int64_t now;
    {
        std::lock_guard<std::mutex> lk(notes_mu_);
        now = d_.clock.mono_ms();
        if (const std::int64_t wait = notices_.take(ctx.device_id, now))
            throw RpcError(ErrorCode::RateLimited, "too many notices from this device or on this console", {{"retry_after_ms", wait}});
    }
    auto sent = d_.platform.notifier->show_notice(*shown);
    const bool nothing_sent = sent.code() == OutcomeCode::Unavailable, refused = sent && sent.value() < 0;
    if (nothing_sent || refused) {  // nothing was shown: not counted
        std::lock_guard<std::mutex> lk(notes_mu_);
        notices_.give_back(ctx.device_id, now);
    }
    if (nothing_sent) throw RpcError(ErrorCode::RateLimited, sent.message(), {{"retry_after_ms", 1000}});
    char status[32] = "";
    if (sent) std::snprintf(status, sizeof status, "request returned 0x%08X", static_cast<unsigned>(sent.value()));
    d_.log.log(sent && !refused ? LogLevel::Info : LogLevel::Warn, "notify",
               "notice from " + ctx.device_id + " (" + std::to_string(P::utf8_length(text)) + " code points): " + (sent ? status : sent.message()));
    if (refused) throw RpcError(ErrorCode::BackendError, "the console refused the notice");
    if (!sent) throw RpcError(to_error(sent.code(), sent.message()));
    return json::object();
}

// Draft 1.2 (nova-sdk PROTOCOL.md §10.5): every key in order, each redacted here before it leaves; at most one
// probe per device in 10 s. Only the key names and statuses are logged, never a value.
json Bridge::discovery_probe(const RpcContext& ctx) {
    const auto& p = d_.platform;
    if (!p.discovery) throw RpcError(ErrorCode::CapabilityUnsupported, "discovery is not supported");
    const std::int64_t now = d_.clock.mono_ms();
    {
        std::lock_guard<std::mutex> lk(notes_mu_);
        auto it = probes_.find(ctx.device_id);
        if (it != probes_.end() && now - it->second < 10'000)
            throw RpcError(ErrorCode::RateLimited, "one probe per device in 10 s", {{"retry_after_ms", it->second + 10'000 - now}});
        probes_[ctx.device_id] = now;
    }
    // Outcome -> status: NotFound and Unsupported are "missing" (no such value here), other failures "unavailable".
    auto status_of = [](OutcomeCode c) { return c == OutcomeCode::NotFound || c == OutcomeCode::Unsupported ? "missing" : "unavailable"; };
    std::optional<std::vector<Metric>> metrics;
    std::optional<Outcome<std::optional<GameInfo>>> game;
    json items = json::array();
    std::string summary;
    for (const auto& k : P::kDiscoveryKeys) {
        const std::string key(k.key), type(k.type);
        json item = {{"key", key}, {"status", "missing"}};
        json raw;
        if (key == "firmware") {
            auto fw = p.info->firmware_version();
            if (fw) raw = fw.value();
            else item["status"] = status_of(fw.code());
        } else if (key.rfind("sysctl.", 0) == 0) {
            auto v = p.discovery->sysctl(key.substr(7), type == "integer");
            if (v) raw = v.value();
            else item["status"] = status_of(v.code());
        } else if (key.rfind("temperature.", 0) == 0) {
            if (!metrics) {
                auto m = p.telemetry->sample();
                metrics = m ? m.value() : std::vector<Metric>{};
            }
            const std::string id = key.substr(12) + ".temperature";  // cpu.temperature, soc.temperature
            for (const auto& m : *metrics)
                if (m.id == id) {
                    if (m.quality == MetricQuality::Measured && m.value) raw = *m.value;
                    else item["status"] = "unavailable";  // estimated or unread: not evidence
                }
        } else {  // title.running, title.id: never the title's name
            if (!game) game = p.games->active_game();
            if (!*game) item["status"] = status_of(game->code());
            else if (key == "title.running") raw = game->value().has_value();
            else if (game->value()) raw = game->value()->title_id;
        }
        if (!raw.is_null()) {
            if (key == "title.id") {
                const bool ok = P::is_valid_title_id(raw.get<std::string>());
                item["status"] = ok ? "ok" : "withheld";
                if (ok) item["value"] = raw;
            } else if (type == "string") {
                auto r = P::redact_evidence(raw.get<std::string>());
                item["status"] = r ? "ok" : "withheld";
                if (r) item["value"] = *r;
            } else {
                item["status"] = "ok";
                item["value"] = raw;
            }
        }
        summary += " " + key + "=" + item["status"].get<std::string>();
        items.push_back(std::move(item));
    }
    d_.log.log(LogLevel::Info, "discovery", "probe for " + ctx.device_id + ":" + summary);
    return {{"redaction", "v1"}, {"items", items}};
}

// Draft 1.2 (nova-sdk PROTOCOL.md §10.8). The notice is not one of console.notify: it has its own limits.
decltype(RpcContext::later) Bridge::remote_play_begin(const RpcContext& ctx) {
    auto s = find(ctx.conn_id);
    if (!s) throw RpcError(ErrorCode::Internal, "session gone");
    std::string client;
    {
        std::lock_guard<std::mutex> lk(s->mu);
        client = s->client_name;
    }
    return remote_play_.begin(ctx.device_id, ctx.conn_id, [&] {
        const auto shown = d_.platform.notifier->show_notice(P::notice_text(client, "Remote Play registration started").value());
        return shown && shown.value() >= 0;
    });
}

std::vector<Notification> Bridge::notifications() const {
    std::lock_guard<std::mutex> lk(notes_mu_);
    return notes_;
}

json Bridge::update_subscriptions(std::uint64_t conn_id, const std::vector<std::string>& patterns, bool add) {
    auto s = find(conn_id);
    if (!s) throw RpcError(ErrorCode::Internal, "session gone");
    std::lock_guard<std::mutex> lk(s->mu);
    if (add) {
        auto next = s->subs;
        for (auto& p : patterns)
            if (std::find(next.begin(), next.end(), p) == next.end()) next.push_back(p);
        // §8: over the limit the request fails and the set stays as it was.
        if (next.size() > 64) throw RpcError(ErrorCode::InvalidRequest, "at most 64 subscription patterns per connection");
        s->subs = std::move(next);
    } else if (patterns.empty()) {
        s->subs.clear();
    } else {
        for (auto& p : patterns) s->subs.erase(std::remove(s->subs.begin(), s->subs.end(), p), s->subs.end());
    }
    return {{"subscribed", s->subs}};
}

json Bridge::sessions_json(std::uint64_t only) const {
    std::vector<std::shared_ptr<Session>> all;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : sessions_)
            if (!only || id == only) all.push_back(s);
    }
    json arr = json::array();
    const std::int64_t now = d_.clock.mono_ms();
    for (auto& s : all) {
        std::lock_guard<std::mutex> lk(s->mu);
        if (!s->authenticated || now >= s->expires_mono) continue;  // valid sessions only, as deliver() decides
        arr.push_back({{"session_id", "c" + std::to_string(s->id)},
                       {"device_id", s->device_id},
                       {"client_name", s->client_name},
                       {"client_kind", std::string(P::to_string(s->kind))},
                       {"started_at", iso8601(s->login_wall)},
                       {"active", true}});
    }
    return arr;
}

P::Response Bridge::handle_auth(Session& s, const P::Request& req, decltype(RpcContext::later)& later) {
    if (!rng_ok_) return P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnavailable, kNoRng));
    Params p(req.params);
    const std::int64_t now = d_.clock.mono_ms();
    try {
        if (req.method == "auth.pair.begin") {
            std::string name = p.str("client_name", 64);
            auto kind = P::client_kind_from_string(p.str("client_kind", 16));
            if (!kind) Params::invalid("params.client_kind must be tv or desktop");
            // §4.1: absent/empty requests the default grant; unknown names (a newer minor) are ignored.
            auto names = p.str_array("requested_scopes", 32, 32, false);
            ScopeSet scopes = names.empty() ? P::default_scopes(*kind) : ScopeSet();
            for (auto& n : names)
                if (auto sc = P::scope_from_string(n)) scopes.add(*sc);
            std::string nonce = p.str("client_nonce", 64);
            if (!P::is_lower_hex(nonce, 32)) Params::invalid("params.client_nonce must be 32 lowercase hex chars");
            auto r = auth_.pair_begin(s.id, s.remote, name, *kind, scopes, nonce);
            if (!r) return P::Response::failure(req.id, r.error);
            const json result = {{"pairing_id", r.value->pairing_id},
                                 {"expires_in_ms", r.value->expires_in_ms},
                                 {"code_shown_on", r.value->screen ? "screen" : "output"}};
            // Answered once the console has: its call runs on another thread and may never return. A shorter deadline_ms
            // ends the wait here, so that the pairing the client will not hear of is dropped with it.
            const std::int64_t wait = std::min<std::int64_t>(kScreenAnswerMs, req.deadline_ms.value_or(kScreenAnswerMs));
            if (r.value->screen)
                later = [this, result, id = r.value->pairing_id, screen = r.value->screen, until = now + wait]()
                    -> std::optional<Outcome<json>> {
                    const int status = *screen;
                    if (status > 0) return Outcome<json>::ok(result);
                    if (status == 0 && d_.clock.mono_ms() < until) return std::nullopt;
                    auth_.cancel_pairing(id);
                    d_.log.log(LogLevel::Warn, "auth", status < 0 ? "pairing dropped: the screen did not take the code"
                                                                  : "pairing dropped: no answer from the console's notification call", id);
                    return Outcome<json>::unavailable("the console's screen did not show the pairing code; try again");
                };
            return P::Response::success(req.id, result);
        }
        // pair.complete and login count towards the per-address failed-login limit.
        if (std::int64_t wait = login_limiter_.blocked_for(s.remote, now))
            return P::Response::failure(req.id, ErrorInfo::make(ErrorCode::RateLimited, "too many failed attempts",
                                                                {{"retry_after_ms", wait}}));
        if (req.method == "auth.pair.complete") {
            auto r = auth_.pair_complete(s.id, p.str("pairing_id", 64), p.str("proof", 64));
            if (!r) {
                // Only a wrong proof for a live pairing counts; an unknown or expired id is NOT_FOUND.
                if (r.error.code != ErrorCode::NotFound) login_limiter_.record_failure(s.remote, now);
                return P::Response::failure(req.id, r.error);
            }
            return P::Response::success(req.id, {{"device_id", r.value->device_id},
                                                 {"device_secret", r.value->device_secret},
                                                 {"granted_scopes", r.value->granted.to_strings()}});
        }
        // auth.login
        std::string device_id = p.str("device_id", 64);
        std::string nonce = p.str("client_nonce", 64);
        std::string proof = p.str("proof", 64);
        if (!P::is_lower_hex(nonce, 32)) Params::invalid("params.client_nonce must be 32 lowercase hex chars");
        if (s.authenticated) return P::Response::failure(req.id, ErrorInfo::make(ErrorCode::Conflict, "already logged in"));
        auto r = auth_.login(device_id, s.server_nonce, nonce, proof);
        if (!r) {
            login_limiter_.record_failure(s.remote, now);
            d_.log.log(LogLevel::Warn, "auth", "login failed from " + s.remote, "c" + std::to_string(s.id));
            return P::Response::failure(req.id, r.error);
        }
        s.authenticated = true;
        s.device_id = r.value->device_id;
        s.client_name = r.value->client_name;
        s.kind = r.value->kind;
        s.scopes = r.value->scopes;
        s.key = r.value->session_key;
        s.last_seq = 0;
        s.expires_mono = now + r.value->session_ttl_ms;
        s.login_wall = d_.clock.wall_ms();
        return P::Response::success(req.id, {{"session_expires_in_ms", r.value->session_ttl_ms},
                                             {"granted_scopes", s.scopes.to_strings()},
                                             {"capabilities", caps_.manifest(s.scopes)}});
    } catch (const RpcError& e) {
        return P::Response::failure(req.id, e.info);
    } catch (const std::exception&) {
        if (rng_works()) return P::Response::failure(req.id, ErrorInfo::make(ErrorCode::Internal, "authentication failed internally"));
        rng_ok_ = false;  // the random source failed after startup
        d_.log.log(LogLevel::Error, "auth", kNoRng);
        return P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnavailable, kNoRng));
    }
}

void Bridge::on_text(std::uint64_t conn_id, const std::string& text) {
    auto s = find(conn_id);
    if (!s) return;
    ++s->in_flight;
    struct InFlight {
        std::atomic<int>& n;
        ~InFlight() { --n; }
    } guard{s->in_flight};
    const std::string cid = "c" + std::to_string(conn_id);

    if (text.size() > P::kMaxMessageBytes) {
        send(*s, P::Response::failure(std::nullopt, ErrorInfo::make(ErrorCode::PayloadTooLarge, "message over 256 KiB")));
        s->conn->close(P::ws::close_code::MessageTooBig, "message too big");
        return;
    }
    auto decoded = P::decode_request(text);
    const std::optional<std::string> rid = decoded.id;
    std::unique_lock<std::mutex> lk(s->mu);
    if (s->closed) return;
    if (s->expired) {  // §3.1: nothing is answered after SESSION_EXPIRED (the close is already under way)
        lk.unlock();
        s->conn->close(P::ws::close_code::PolicyViolation, "expired");
        return;
    }
    if (static_cast<std::size_t>(s->in_flight.load()) + s->waiting.size() > P::kMaxInFlight) {
        lk.unlock();
        return send(*s, P::Response::failure(rid, ErrorInfo::make(ErrorCode::RateLimited, "more than 64 requests in flight",
                                                                   {{"retry_after_ms", 100}})));
    }
    const std::int64_t now = d_.clock.mono_ms();
    if (std::int64_t wait = s->bucket.take(now)) {
        lk.unlock();
        return send(*s, P::Response::failure(rid, ErrorInfo::make(ErrorCode::RateLimited, "rate limit exceeded",
                                                                   {{"retry_after_ms", wait}})));
    }
    if (!decoded) {
        lk.unlock();
        return send(*s, P::Response::failure(rid, decoded.error));
    }
    const P::Request& req = *decoded.value;
    auto fail_close = [&](ErrorCode code, const std::string& msg, const char* reason) {
        s->authenticated = false;
        lk.unlock();
        send(*s, P::Response::failure(req.id, ErrorInfo::make(code, msg)));
        s->conn->close(P::ws::close_code::PolicyViolation, reason);  // §1: replay | revoked
        remote_play_.drop_session(conn_id);
    };

    if (s->authenticated) {
        if (!req.seq || !req.mac || *req.seq <= s->last_seq || !P::verify_mac(s->key, text, *req.mac)) {
            d_.log.log(LogLevel::Warn, "bridge", "replay or bad mac; closing", cid);
            return fail_close(ErrorCode::ReplayDetected, "seq not increasing or bad mac", "replay");
        }
        s->last_seq = *req.seq;
        // A signed request read after the lifetime, before tick() ended the session, is not executed.
        // No re-login here: it would reuse this connection's server_nonce, hence the session key.
        if (now >= s->expires_mono) {
            s->authenticated = false;
            s->expired = true;
            lk.unlock();
            return end_expired(*s, req.id);
        }
        if (!auth_.is_active(s->device_id)) return fail_close(ErrorCode::Unauthenticated, "device revoked", "revoked");
    }
    const P::MethodInfo* m = P::find_method(req.method);
    if (!m || (!rpc_.has(req.method) && req.method.rfind("auth.", 0) != 0)) {
        lk.unlock();
        return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::MethodNotFound, "unknown method " + req.method)));
    }
    if (!s->authenticated && !m->allowed_before_login) {
        lk.unlock();
        return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::Unauthenticated, "login required")));
    }
    if (req.method == "auth.pair.begin" || req.method == "auth.pair.complete" || req.method == "auth.login") {
        decltype(RpcContext::later) later;
        P::Response r = handle_auth(*s, req, later);
        if (later) {
            s->waiting.push_back({req.id, std::nullopt, now, std::move(later)});  // keeps its own time
            lk.unlock();
            send_ready(*s);
            return;
        }
        lk.unlock();
        if (r.ok && req.method == "auth.login") {
            d_.bus.publish(BusEvent{"device.connected", {{"device_id", s->device_id}, {"client_name", s->client_name},
                                                         {"client_kind", std::string(P::to_string(s->kind))}}});
            d_.bus.publish(BusEvent{"session.started", {{"session_id", cid}, {"device_id", s->device_id}}});
        }
        return send(*s, r);
    }
    // §3.1 order: capability unsupported, then scope, then capability unavailable.
    std::optional<P::Capability> cap;
    if (!m->capability.empty()) {
        cap = caps_.find(std::string(m->capability));
        if (!cap || !cap->supported) {
            lk.unlock();
            return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnsupported,
                                                                         "capability " + std::string(m->capability) + " is not supported by the provider")));
        }
    }
    // §4.2: a session may revoke its own device without ADMIN_OPERATIONS.
    const bool own_revoke = req.method == "auth.devices.revoke" && req.params.is_object() &&
                            req.params.value("device_id", json()) == s->device_id;
    if (s->authenticated && m->scope && !s->scopes.has(*m->scope) && !own_revoke) {
        lk.unlock();
        return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::PermissionDenied,
                                                                     "requires scope " + std::string(P::to_string(*m->scope)))));
    }
    if (cap && !cap->available) {
        lk.unlock();
        if (req.method == "remoteplay.register.end") remote_play_.drop_device(s->device_id);  // given up all the same
        return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnavailable,
                                                                     "capability " + std::string(m->capability) + " is unavailable")));
    }
    RpcContext ctx;
    ctx.conn_id = conn_id;
    ctx.authenticated = s->authenticated;
    ctx.device_id = s->device_id;
    ctx.scopes = s->scopes;
    ctx.remote_address = s->remote;
    ctx.server_nonce = s->server_nonce;
    ctx.request = &req;
    lk.unlock();  // handlers run without the session lock

    const std::int64_t start = d_.clock.mono_ms();
    P::Response r = rpc_.dispatch(ctx);
    if (ctx.later) {
        lk.lock();
        s->waiting.push_back({req.id, req.deadline_ms, start, std::move(ctx.later)});
        return;
    }
    if (past_deadline(req.deadline_ms, d_.clock.mono_ms() - start)) r = deadline_exceeded(req.id);
    if (!r.ok && r.error.code == ErrorCode::Internal)
        d_.log.log(LogLevel::Error, "rpc", "internal error in " + req.method, cid);
    send(*s, r);
    if (ctx.after_send) ctx.after_send();
}

}  // namespace nova::hen::bridge
