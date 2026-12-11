// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/bridge.hpp"

#include <algorithm>

#include <nova/protocol/auth.hpp>
#include <nova/protocol/methods.hpp>
#include <nova/protocol/version.hpp>
#include <nova/protocol/websocket.hpp>

using nlohmann::json;
namespace P = nova::protocol;

namespace nova::hen::bridge {

namespace {
const char* kNoRng = "secure random source unavailable: pairing and login are disabled until the NOVA Runtime restarts with one";
bool rng_works() {
    unsigned char b[32];
    return P::random_bytes(b, sizeof b);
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
    std::vector<std::string> subs;
    TokenBucket bucket;
};

Bridge::Bridge(BridgeDeps deps)
    : d_(std::move(deps)),
      auth_(d_.data_dir + "/devices.json", *d_.platform.notifier, d_.clock, d_.log, d_.config.get().security),
      caps_(d_.platform),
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
    std::vector<std::shared_ptr<Session>> victims;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : sessions_) victims.push_back(s);
    }
    for (auto& s : victims) {
        std::lock_guard<std::mutex> lk(s->mu);
        if (s->authenticated && s->device_id == device_id) {
            s->authenticated = false;
            s->conn->close(P::ws::close_code::PolicyViolation, "device revoked");
        }
    }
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
    {
        std::lock_guard<std::mutex> lk(mu_);
        s->id = next_conn_++;
        sessions_[s->id] = s;
    }
    auto hen = d_.platform.hen->info();
    P::Event hello = broker_.make(BusEvent{"hello",
                                           {{"server_nonce", s->server_nonce},
                                            {"bridge_version", kBridgeVersion},
                                            {"protocol_versions", {std::string(P::kProtocolVersion)}},
                                            {"provider", hen ? hen.value().id : "unknown"}}});
    s->conn->send_text(P::encode(hello));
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
    const std::string text = P::encode(broker_.make(ev));
    std::vector<std::shared_ptr<Session>> all;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : sessions_) all.push_back(s);
    }
    const std::int64_t now = d_.clock.mono_ms();
    for (auto& s : all) {
        bool match = false;
        {
            std::lock_guard<std::mutex> lk(s->mu);
            if (!s->authenticated || now >= s->expires_mono || !s->scopes.has(Scope::ReadSystem)) continue;
            for (auto& p : s->subs) match = match || event_matches(p, ev.name);
        }
        if (match) s->conn->send_text(text);
    }
}

void Bridge::add_notification(const std::string& level, const std::string& title, const std::string& message) {
    std::lock_guard<std::mutex> lk(notes_mu_);
    notes_.push_back({"n-" + std::to_string(next_note_++), d_.clock.wall_ms(), level, title, message, false});
    if (notes_.size() > 100) notes_.erase(notes_.begin());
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
        for (auto& p : patterns)
            if (std::find(s->subs.begin(), s->subs.end(), p) == s->subs.end()) s->subs.push_back(p);
        if (s->subs.size() > 64) {
            s->subs.resize(64);
            throw RpcError(ErrorCode::InvalidRequest, "at most 64 subscriptions per connection");
        }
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

P::Response Bridge::handle_auth(Session& s, const P::Request& req) {
    if (!rng_ok_) return P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnavailable, kNoRng));
    Params p(req.params);
    const std::int64_t now = d_.clock.mono_ms();
    try {
        if (req.method == "auth.pair.begin") {
            std::string name = p.str("client_name", 64);
            auto kind = P::client_kind_from_string(p.str("client_kind", 16));
            if (!kind) Params::invalid("params.client_kind must be tv or desktop");
            auto scopes = ScopeSet::from_strings(p.str_array("requested_scopes", P::kScopeCount, 32, false));
            if (!scopes) Params::invalid("params.requested_scopes contains an unknown scope");
            std::string nonce = p.str("client_nonce", 64);
            if (!P::is_lower_hex(nonce, 32)) Params::invalid("params.client_nonce must be 32 lowercase hex chars");
            auto r = auth_.pair_begin(s.id, name, *kind, *scopes, nonce);
            if (!r) return P::Response::failure(req.id, r.error);
            return P::Response::success(req.id, {{"pairing_id", r.value->pairing_id}, {"expires_in_ms", r.value->expires_in_ms}});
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
    if (s->in_flight.load() > static_cast<int>(P::kMaxInFlight))
        return send(*s, P::Response::failure(rid, ErrorInfo::make(ErrorCode::RateLimited, "more than 64 requests in flight",
                                                                   {{"retry_after_ms", 100}})));
    std::unique_lock<std::mutex> lk(s->mu);
    if (s->closed) return;
    if (s->expired) {  // §4.3: the message after SESSION_EXPIRED ends the connection
        lk.unlock();
        s->conn->close(P::ws::close_code::PolicyViolation, "session expired");
        return;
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
    auto fail_close = [&](ErrorCode code, const std::string& msg) {
        s->authenticated = false;
        lk.unlock();
        send(*s, P::Response::failure(req.id, ErrorInfo::make(code, msg)));
        s->conn->close(P::ws::close_code::PolicyViolation, msg);
    };

    if (s->authenticated) {
        if (!req.seq || !req.mac || *req.seq <= s->last_seq || !P::verify_mac(s->key, text, *req.mac)) {
            d_.log.log(LogLevel::Warn, "bridge", "replay or bad mac; closing", cid);
            return fail_close(ErrorCode::ReplayDetected, "seq not increasing or bad mac");
        }
        s->last_seq = *req.seq;
        // Only a correctly signed request learns that the session expired; it is not executed.
        // No re-login here: it would reuse this connection's server_nonce, hence the session key.
        if (now >= s->expires_mono) {
            s->authenticated = false;
            s->expired = true;
            lk.unlock();
            d_.bus.publish(BusEvent{"session.ended", {{"session_id", cid}, {"device_id", s->device_id}}});
            return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::SessionExpired,
                                                                         "session expired: reconnect and log in again")));
        }
        if (!auth_.is_active(s->device_id)) return fail_close(ErrorCode::Unauthenticated, "device revoked");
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
        P::Response r = handle_auth(*s, req);
        lk.unlock();
        if (r.ok && req.method == "auth.login") {
            d_.bus.publish(BusEvent{"device.connected", {{"device_id", s->device_id}, {"client_name", s->client_name},
                                                         {"client_kind", std::string(P::to_string(s->kind))}}});
            d_.bus.publish(BusEvent{"session.started", {{"session_id", cid}, {"device_id", s->device_id}}});
        }
        return send(*s, r);
    }
    if (s->authenticated && m->scope && !s->scopes.has(*m->scope)) {
        lk.unlock();
        return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::PermissionDenied,
                                                                     "requires scope " + std::string(P::to_string(*m->scope)))));
    }
    if (!m->capability.empty()) {
        auto cap = caps_.find(std::string(m->capability));
        if (!cap || !cap->supported) {
            lk.unlock();
            return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnsupported,
                                                                         "capability " + std::string(m->capability) + " is not supported by the provider")));
        }
        if (!cap->available) {
            lk.unlock();
            return send(*s, P::Response::failure(req.id, ErrorInfo::make(ErrorCode::CapabilityUnavailable,
                                                                         "capability " + std::string(m->capability) + " is unavailable")));
        }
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
    if (req.deadline_ms && d_.clock.mono_ms() - start > static_cast<std::int64_t>(*req.deadline_ms))
        r = P::Response::failure(req.id, ErrorInfo::make(ErrorCode::DeadlineExceeded, "deadline passed"));
    if (!r.ok && r.error.code == ErrorCode::Internal)
        d_.log.log(LogLevel::Error, "rpc", "internal error in " + req.method, cid);
    send(*s, r);
    if (ctx.after_send) ctx.after_send();
}

}  // namespace nova::hen::bridge
