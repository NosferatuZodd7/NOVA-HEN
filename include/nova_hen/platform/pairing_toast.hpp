// SPDX-License-Identifier: GPL-3.0-or-later
// On-screen toasts: post() for the pairing code, without waiting (CAPABILITY_FEASIBILITY.md §4.8), and show()
// for a console.notify text, which waits a moment for the call's status.
// The console call can block, so it never runs on the caller's (Bridge) thread: each post
// starts a detached thread, and at most one is in flight. A busy or skipped toast is dropped. Every post reports one outcome line (the
// console call's status, or why nothing was sent) for the log. The text is passed only to
// `send`: it is never logged and never part of an outcome. Needs a hardware test before release.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

class PairingToast {
public:
    using Send = std::function<int(const std::string& text)>;              // the console call's status
    using Report = std::function<void(const std::string& outcome)>;      // may run on the toast thread
    explicit PairingToast(Send send) : s_(std::make_shared<State>()) { s_->send = std::move(send); }

    // Shows `text` only if `still_pending()` is true when the toast thread runs. Returns false when
    // nothing was started (a toast is still in flight, e.g. a wedged call, or no thread could start). Otherwise `done`
    // is told on the toast thread whether the console took the text; never, if its call does not return.
    bool post(std::string text, std::function<bool()> still_pending, Report report, std::function<void(bool shown)> done = {}) {
        if (s_->busy.exchange(true)) {
            report("skipped (one already in flight)");
            return false;
        }
        try {
            // Detached and holding only shared state: a wedged call never blocks shutdown.
            std::thread([s = s_, text = std::move(text), still_pending = std::move(still_pending), report,
                         done = std::move(done)] {
                std::string outcome = "skipped (pairing no longer pending)";
                bool shown = false;
                if (still_pending()) {
                    const int status = s->send(text);
                    shown = status >= 0;
                    char rc[16];
                    std::snprintf(rc, sizeof rc, "0x%08X", static_cast<unsigned>(status));
                    outcome = std::string("request returned ") + rc;
                }
                s->busy = false;
                report(outcome);
                if (done) done(shown);
            }).detach();
        } catch (...) {
            s_->busy = false;
            report("skipped (no thread could start)");
            return false;
        }
        return true;
    }

    // Shows `text` and gives the console call's status. Unavailable: nothing was sent (one is still in flight, or
    // no thread could start). BackendError: the call has not returned within `wait`; it may still show the text,
    // and until it returns the next ones are Unavailable.
    Outcome<int> show(std::string text, std::chrono::milliseconds wait = std::chrono::seconds(2)) {
        auto status = std::make_shared<std::promise<int>>();
        auto returned = status->get_future();
        if (s_->busy.exchange(true)) return Outcome<int>::unavailable("a notice is still being shown");
        try {
            std::thread([s = s_, text = std::move(text), status] {
                const int rc = s->send(text);
                s->busy = false;
                status->set_value(rc);
            }).detach();
        } catch (...) {
            s_->busy = false;
            return Outcome<int>::unavailable("no thread could start");
        }
        if (returned.wait_for(wait) != std::future_status::ready)
            return Outcome<int>::backend_error("the console's notification call has not returned");
        return Outcome<int>::ok(returned.get());
    }

private:
    struct State {
        Send send;
        std::atomic<bool> busy{false};
    };
    std::shared_ptr<State> s_;
};

}  // namespace nova::hen
