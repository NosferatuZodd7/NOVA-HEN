// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10.8): the users signed in, and one registration PIN at a time for a Remote Play
// client. Off unless config features.remote_play. The PIN and the account ids go into the answer only: never into a
// log, event, error or notice.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nova/protocol/envelope.hpp>

#include "nova_hen/bridge/rate_limiter.hpp"
#include "nova_hen/bridge/rpc.hpp"
#include "nova_hen/common/logging.hpp"
#include "nova_hen/core/clock.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen::bridge {

inline constexpr std::int64_t kRegisterPinMs = 120'000;               // how long a PIN lives here (at most 300 s, §10.8)
inline constexpr std::chrono::milliseconds kRemotePlayCallWait{3000};  // how long an answer waits for the console's call

// The console's calls run one after another on one detached thread, which exists only while there are any; those that
// end a PIN go before the rest. One that never returns holds that thread, and no connection or shutdown; what is asked
// meanwhile is answered CAPABILITY_UNAVAILABLE.
class RemotePlay {
public:
    using Later = decltype(RpcContext::later);

    // Waits, for `kRemotePlayCallWait` at most, until the console's functions have been looked for.
    RemotePlay(std::shared_ptr<IRemotePlayProvider> provider, bool enabled, const IClock& clock, Logger& log);
    ~RemotePlay() { stop(); }
    ProviderSupport users_support() const;
    ProviderSupport register_support() const;

    // The three methods, only while their capability is available. They throw RpcError.
    Later users();  // whoever asks before a waiting call has started shares its answer
    // `show_notice`: false when the screen did not take the notice. Called without a lock; may take a few seconds.
    Later begin(const std::string& device_id, std::uint64_t conn_id, const std::function<bool()>& show_notice);
    Later end(const std::string& device_id);

    // These invalidate the PIN and never wait for the console.
    void drop_session(std::uint64_t conn_id);
    void drop_device(const std::string& device_id);
    void tick();  // drops an expired PIN; writes to the log what the calls had to say
    // Waits, for `kRemotePlayCallWait` at most, until the console has been told. No PIN is made afterwards.
    void stop();

private:
    using Steady = std::chrono::steady_clock;
    struct Pin {  // guarded by Shared::mu
        std::string device_id;
        std::uint64_t conn_id = 0;
        std::int64_t expires_mono = 0;
        bool dropped = false;  // given up: it goes to nobody
        bool answered = false;  // the console's call has returned
        bool made = false;      // the console has it, and was not told to forget it
        int status = 0;
        std::uint32_t value = 0;
    };
    struct Users {  // the answer of one call, guarded by Shared::mu
        Steady::time_point until;  // nobody waits for it after this
        bool done = false;
        int status = 0;
        std::vector<ConsoleUser> list;
    };
    struct Shared {  // with the thread, which may outlive this object
        std::shared_ptr<IRemotePlayProvider> provider;
        std::mutex mu;  // guards everything below; never held during a call of the console
        std::condition_variable idle;
        std::deque<std::function<void()>> calls;  // the first one is running
        Steady::time_point running_since;
        bool late = false;    // an answer was given up while it ran
        bool loaded = false;
        bool owed = false;               // the console refused to forget the last PIN
        std::shared_ptr<Users> waiting;  // the call that is in `calls` and has not started
        std::vector<std::pair<LogLevel, std::string>> notes;  // for the log, which the thread cannot reach
    };
    static void run(Shared& s);
    static void invalidate(Shared& s);  // on the thread
    // With s_->mu held:
    bool post(std::function<void()> call, bool next = false);  // next: before every other call that waits
    bool stuck() const;
    std::optional<Outcome<nlohmann::json>> not_yet(Steady::time_point until);  // nullopt, or the error once it is past
    void drop(const std::shared_ptr<Pin>& pin);
    void drop_expired();

    void wait_idle();
    void flush_notes();
    ProviderSupport support(ProviderSupport (IRemotePlayProvider::*ask)() const) const;

    const bool enabled_;
    const IClock& clock_;
    Logger& log_;
    std::shared_ptr<Shared> s_ = std::make_shared<Shared>();
    // Guarded by s_->mu.
    std::shared_ptr<Pin> live_;  // the console's one PIN, also while it is being made
    WindowLimiter begun_{nova::protocol::kMaxRegistersPerDevice, nova::protocol::kMaxRegistersPerConsole, nova::protocol::kRegisterWindowMs};
    bool stopped_ = false;
};

}  // namespace nova::hen::bridge
