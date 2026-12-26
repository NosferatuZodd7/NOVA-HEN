// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/remote_play.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>

#include <nova/protocol/websocket.hpp>

using nlohmann::json;
namespace P = nova::protocol;

namespace nova::hen::bridge {

namespace {

const char* kNoAnswer = "the console has not answered; NOVA tries nothing else until it does";
constexpr std::size_t kMaxUsers = 16;  // PROTOCOL.md §10.8

std::string hex(int status) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08X", static_cast<unsigned>(status));
    return b;
}

std::string shown_name(const std::string& raw) {
    if (!P::ws::is_valid_utf8(raw)) return {};
    std::string s = P::display_safe(raw);
    while (P::utf8_length(s) > 64) s.pop_back();  // whole characters only: a lead byte counts until it goes
    return s;
}

json users_json(const std::vector<ConsoleUser>& users) {
    json arr = json::array();
    for (const auto& u : users) {
        if (arr.size() == kMaxUsers) break;
        json j = {{"user_id", u.id}, {"name", shown_name(u.name)}, {"foreground", u.foreground}};
        if (u.account_id) {
            const auto id = P::encode_account_id(*u.account_id);
            j["account_id"] = id ? json(*id) : json(nullptr);
        }
        arr.push_back(std::move(j));
    }
    return {{"users", arr}};
}

}  // namespace

RemotePlay::RemotePlay(std::shared_ptr<IRemotePlayProvider> provider, bool enabled, const IClock& clock, Logger& log)
    : enabled_(enabled), clock_(clock), log_(log) {
    s_->provider = std::move(provider);
    if (!s_->provider || !enabled_) return;
    {
        std::lock_guard<std::mutex> lk(s_->mu);
        post([s = s_.get()] {
            s->provider->load();
            std::lock_guard<std::mutex> l(s->mu);
            s->loaded = true;
        });
    }
    wait_idle();
}

ProviderSupport RemotePlay::support(ProviderSupport (IRemotePlayProvider::*ask)() const) const {
    if (!s_->provider) return {false, false, {"no Remote Play provider on this platform"}};
    std::lock_guard<std::mutex> lk(s_->mu);
    if (enabled_ && !s_->loaded) return {true, false, {"the console has not finished loading the functions this needs"}};
    ProviderSupport s = (s_->provider.get()->*ask)();
    if (!s.supported) return s;  // before "off": turning it on would not bring what the platform does not have
    if (!enabled_)
        return {false, false, {"off by default: set features.remote_play to true in the config, and on a console features.screen_approval too: "
                               "only a code on its screen gives PAIR_REMOTE_PLAY (draft 1.2, needs hardware test)"}};
    if (stuck()) return {true, false, {kNoAnswer}};
    return s;
}
ProviderSupport RemotePlay::users_support() const { return support(&IRemotePlayProvider::users_support); }
ProviderSupport RemotePlay::register_support() const { return support(&IRemotePlayProvider::register_support); }

void RemotePlay::run(Shared& s) {
    std::unique_lock<std::mutex> lk(s.mu);
    while (!s.calls.empty()) {
        s.running_since = Steady::now();
        const auto call = s.calls.front();
        lk.unlock();
        try {
            call();
        } catch (...) {  // nothing may leave a thread: it would end NOVA
        }
        lk.lock();
        s.calls.pop_front();
        s.late = false;
    }
    s.idle.notify_all();
}

bool RemotePlay::post(std::function<void()> call, bool next) {
    s_->calls.insert(next && !s_->calls.empty() ? s_->calls.begin() + 1 : s_->calls.end(), std::move(call));
    if (s_->calls.size() > 1) return true;
    s_->running_since = Steady::now();
    try {
        std::thread([s = s_] { run(*s); }).detach();
    } catch (const std::exception&) {
        s_->calls.clear();
        s_->notes.emplace_back(LogLevel::Error, "no thread could start for a call of the console");
        return false;
    }
    return true;
}

bool RemotePlay::stuck() const {
    return !s_->calls.empty() && (s_->late || Steady::now() - s_->running_since > kRemotePlayCallWait);
}

std::optional<Outcome<json>> RemotePlay::not_yet(Steady::time_point until) {
    if (Steady::now() < until) return std::nullopt;
    s_->late = !s_->calls.empty();
    return Outcome<json>::unavailable(kNoAnswer);
}

void RemotePlay::wait_idle() {
    std::unique_lock<std::mutex> lk(s_->mu);
    if (!s_->idle.wait_for(lk, kRemotePlayCallWait, [&] { return s_->calls.empty(); })) s_->notes.emplace_back(LogLevel::Warn, kNoAnswer);
}

void RemotePlay::invalidate(Shared& s) {
    const int status = s.provider->invalidate_pin();
    std::lock_guard<std::mutex> lk(s.mu);
    s.owed = status != 0;
    s.notes.emplace_back(status ? LogLevel::Warn : LogLevel::Info, "registration PIN invalidated: the console returned " + hex(status));
}

void RemotePlay::drop(const std::shared_ptr<Pin>& pin) {
    pin->dropped = true;
    if (pin->made) post([s = s_.get()] { invalidate(*s); }, true);  // else the call that is making it sees `dropped`
    pin->made = false;
    pin->value = 0;
    if (live_ == pin) live_.reset();
}

void RemotePlay::drop_expired() {
    if (live_ && clock_.mono_ms() >= live_->expires_mono) drop(live_);
}

void RemotePlay::drop_session(std::uint64_t conn_id) {
    std::lock_guard<std::mutex> lk(s_->mu);
    if (live_ && live_->conn_id == conn_id) drop(live_);
}

void RemotePlay::drop_device(const std::string& device_id) {
    std::lock_guard<std::mutex> lk(s_->mu);
    if (live_ && live_->device_id == device_id) drop(live_);
}

void RemotePlay::flush_notes() {
    std::vector<std::pair<LogLevel, std::string>> notes;
    {
        std::lock_guard<std::mutex> lk(s_->mu);
        notes.swap(s_->notes);
    }
    for (const auto& [level, text] : notes) log_.log(level, "remote_play", text);
}

void RemotePlay::tick() {
    {
        std::lock_guard<std::mutex> lk(s_->mu);
        drop_expired();
    }
    flush_notes();
}

void RemotePlay::stop() {
    {
        std::lock_guard<std::mutex> lk(s_->mu);
        if (stopped_) return;
        stopped_ = true;
        if (s_->waiting) s_->waiting->until = {};
        if (s_->owed) post([s = s_.get()] { invalidate(*s); }, true);
        if (live_) drop(live_);
    }
    wait_idle();
    flush_notes();
}

RemotePlay::Later RemotePlay::users() {
    const auto until = Steady::now() + kRemotePlayCallWait;
    std::lock_guard<std::mutex> lk(s_->mu);
    if (stopped_ || stuck()) throw RpcError(ErrorCode::CapabilityUnavailable, kNoAnswer);
    auto a = s_->waiting;
    if (!a) {
        a = std::make_shared<Users>();
        if (!post([s = s_.get(), a] {
                {
                    std::lock_guard<std::mutex> l(s->mu);
                    s->waiting.reset();
                    if (Steady::now() >= a->until) return;
                }
                std::vector<ConsoleUser> found;
                const int status = s->provider->users(found);
                std::lock_guard<std::mutex> l(s->mu);
                a->status = status;
                a->list = std::move(found);
                a->done = true;
            }))
            throw RpcError(ErrorCode::CapabilityUnavailable, kNoAnswer);
        s_->waiting = a;
    }
    a->until = until;
    return [this, a, until]() -> std::optional<Outcome<json>> {
        {
            std::lock_guard<std::mutex> l(s_->mu);
            if (!a->done) return not_yet(until);
        }
        if (a->status) {
            log_.log(LogLevel::Warn, "remote_play", "the console did not give its users: " + hex(a->status));
            throw RpcError(ErrorCode::BackendError, "the console did not give its users", {{"console_code", hex(a->status)}});
        }
        return Outcome<json>::ok(users_json(a->list));
    };
}

RemotePlay::Later RemotePlay::begin(const std::string& device_id, std::uint64_t conn_id, const std::function<bool()>& show_notice) {
    auto pin = std::make_shared<Pin>();
    {
        std::lock_guard<std::mutex> lk(s_->mu);
        if (stopped_) throw RpcError(ErrorCode::CapabilityUnavailable, "NOVA is stopping");
        drop_expired();
        const std::int64_t now = clock_.mono_ms();
        if (live_ && live_->device_id != device_id)
            throw RpcError(ErrorCode::Conflict, "another device is registering for Remote Play", {{"retry_after_ms", live_->expires_mono - now}});
        if (const std::int64_t wait = begun_.take(device_id, now))
            throw RpcError(ErrorCode::RateLimited, "too many Remote Play registrations from this device or on this console", {{"retry_after_ms", wait}});
        if (live_) drop(live_);
        if (stuck()) throw RpcError(ErrorCode::CapabilityUnavailable, kNoAnswer);
        pin->device_id = device_id;
        pin->conn_id = conn_id;
        pin->expires_mono = now + kRegisterPinMs;
        live_ = pin;
    }
    const bool shown = show_notice();
    const auto until = Steady::now() + kRemotePlayCallWait;
    {
        std::lock_guard<std::mutex> lk(s_->mu);
        if (!shown || pin->dropped || !post([s = s_.get(), pin] {
                {
                    std::lock_guard<std::mutex> l(s->mu);
                    if ((pin->answered = pin->dropped)) return;
                }
                std::uint32_t value = 0;
                const int status = s->provider->make_pin(value);
                {
                    std::lock_guard<std::mutex> l(s->mu);
                    pin->answered = true;
                    pin->status = status;
                    if (status) return;
                    if (!pin->dropped && value <= 99'999'999) {
                        s->owed = false;  // the console has one PIN: this one
                        pin->made = true;
                        pin->value = value;
                        return;
                    }
                    pin->dropped = true;
                }
                invalidate(*s);  // made too late, or not a PIN of 8 digits
            })) {
            drop(pin);
            throw RpcError(ErrorCode::CapabilityUnavailable, shown ? "the registration was given up" : "the console's screen did not show the notice; no PIN was made");
        }
    }
    return [this, pin, until]() -> std::optional<Outcome<json>> {
        std::string digits;
        std::int64_t left = 0;
        int status = 0;
        {
            std::lock_guard<std::mutex> l(s_->mu);
            if (!pin->answered) {
                auto given_up = not_yet(until);
                if (given_up) drop(pin);
                return given_up;
            }
            status = pin->status;
            left = pin->expires_mono - clock_.mono_ms();
            if (status || left <= 0) drop(pin);
            if (!status) {
                if (pin->dropped) return Outcome<json>::unavailable("the registration was given up");
                char b[16];
                std::snprintf(b, sizeof b, "%08u", static_cast<unsigned>(pin->value));
                digits = b;
                pin->value = 0;
            }
        }
        if (status) {
            log_.log(LogLevel::Warn, "remote_play", "the console gave no registration PIN: " + hex(status));
            throw RpcError(ErrorCode::BackendError, "the console gave no registration PIN", {{"console_code", hex(status)}});
        }
        log_.log(LogLevel::Info, "remote_play", "registration PIN given to " + pin->device_id);
        return Outcome<json>::ok({{"pin", digits}, {"expires_in_s", std::max<std::int64_t>(1, left / 1000)}});
    };
}

RemotePlay::Later RemotePlay::end(const std::string& device_id) {
    struct Answer {
        bool done = false;
        std::optional<bool> registered;
    };
    auto a = std::make_shared<Answer>();
    const auto until = Steady::now() + kRemotePlayCallWait;
    std::lock_guard<std::mutex> lk(s_->mu);
    drop_expired();
    if (!live_ || live_->device_id != device_id) throw RpcError(ErrorCode::NotFound, "this device has no registration PIN");
    const bool made = live_->made;
    live_->made = false;  // the call below invalidates it
    drop(live_);
    const bool was_stuck = stuck();
    const bool asked = post([s = s_.get(), a, made] {
        int status = 0;
        std::optional<bool> registered = false;  // no PIN was handed out: nothing can have been registered with it
        std::string codes;
        if (made) {
            registered.reset();
            status = s->provider->device_registered(registered, codes);
            if (status) registered.reset();
            if (registered != true) invalidate(*s);
        }
        std::lock_guard<std::mutex> l(s->mu);
        s->notes.emplace_back(LogLevel::Info, std::string("registration ended: registered ") + (!registered ? "unknown" : *registered ? "yes" : "no") +
                                                  (status ? ", the console returned " + hex(status) : "") + (codes.empty() ? "" : ", " + codes));
        a->registered = registered;
        a->done = true;
    }, true);
    if (was_stuck || !asked) throw RpcError(ErrorCode::CapabilityUnavailable, kNoAnswer);
    return [this, a, until]() -> std::optional<Outcome<json>> {
        {
            std::lock_guard<std::mutex> l(s_->mu);
            if (!a->done) return not_yet(until);
        }
        return Outcome<json>::ok({{"registered", a->registered ? json(*a->registered) : json(nullptr)}});
    };
}

}  // namespace nova::hen::bridge
