// SPDX-License-Identifier: GPL-3.0-or-later
// Fire-and-forget on-screen toast for the pairing code (CAPABILITY_FEASIBILITY.md §4.8).
// The console call can block, so it never runs on the caller's (Bridge) thread: each post
// starts a detached thread, and at most one is in flight. A busy or skipped toast is dropped;
// the code has already gone to standard output. Every post reports one outcome line (the
// console call's status, or why nothing was sent) for the log. The text is passed only to
// `send`: it is never logged and never part of an outcome. Needs a hardware test before release.
#pragma once

#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace nova::hen {

class PairingToast {
public:
    using Send = std::function<int(const std::string& text)>;              // the console call's status
    using Report = std::function<void(const std::string& outcome)>;      // may run on the toast thread
    explicit PairingToast(Send send) : s_(std::make_shared<State>()) { s_->send = std::move(send); }

    // Shows `text` only if `still_pending()` is true when the toast thread runs. Returns false when
    // nothing was started (a toast is still in flight, e.g. a wedged call, or no thread could start).
    bool post(std::string text, std::function<bool()> still_pending, Report report) {
        if (s_->busy.exchange(true)) {
            report("skipped (one already in flight)");
            return false;
        }
        try {
            // Detached and holding only shared state: a wedged call never blocks shutdown.
            std::thread([s = s_, text = std::move(text), still_pending = std::move(still_pending), report] {
                std::string outcome = "skipped (pairing no longer pending)";
                if (still_pending()) {
                    char rc[16];
                    std::snprintf(rc, sizeof rc, "0x%08X", static_cast<unsigned>(s->send(text)));
                    outcome = std::string("request returned ") + rc;
                }
                s->busy = false;
                report(outcome);
            }).detach();
        } catch (...) {
            s_->busy = false;
            report("skipped (no thread could start)");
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
