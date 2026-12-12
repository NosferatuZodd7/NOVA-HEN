// SPDX-License-Identifier: GPL-3.0-or-later
// Fire-and-forget on-screen toast for the pairing code (CAPABILITY_FEASIBILITY.md §4.8).
// The console call can block, so it never runs on the caller's (Bridge) thread: each post
// starts a detached thread, and at most one is in flight. A busy, refused or failed toast is
// dropped without a word; the code has already gone to standard output. The text is passed
// only to `send`: it is never logged. Needs a hardware test before release.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace nova::hen {

class PairingToast {
public:
    using Send = std::function<void(const std::string& text)>;
    explicit PairingToast(Send send) : s_(std::make_shared<State>()) { s_->send = std::move(send); }

    // Shows `text` only if `still_pending()` is true when the toast thread runs. Returns false when
    // nothing was started (a toast is still in flight, e.g. a wedged call, or no thread could start).
    bool post(std::string text, std::function<bool()> still_pending) {
        if (s_->busy.exchange(true)) return false;
        try {
            // Detached and holding only shared state: a wedged call never blocks shutdown.
            std::thread([s = s_, text = std::move(text), still_pending = std::move(still_pending)] {
                if (still_pending()) s->send(text);
                s->busy = false;
            }).detach();
        } catch (...) {
            s_->busy = false;
            return false;
        }
        return true;
    }

private:
    struct State {
        Send send;
        std::atomic<bool> busy{false};
    };
    std::shared_ptr<State> s_;
};

}  // namespace nova::hen
