// SPDX-License-Identifier: GPL-3.0-or-later
// Reads of a drive that may never answer: off the caller's thread, with a time limit, apart from every other drive.
#pragma once

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

// Never blocks: begin() hands a read to its drive's thread, and the request is asked again until it has an answer. A
// drive has one thread at most, only while it has reads, and takes them in order (`first` ones before the rest). So one
// that never answers holds that thread and no connection, no other drive and no shutdown.
template <class T>
class DriveReads {
    using Clock = std::chrono::steady_clock;
    struct Entry {
        std::string what;
        std::function<Outcome<T>()> read;
        Clock::time_point until;  // of the last request that waits for it
        std::optional<Outcome<T>> answer;
    };
    struct Drive {  // shared with its thread, which may outlive the owner
        std::mutex mu;  // guards everything below, and the entries' `until` and `answer`
        std::deque<std::shared_ptr<Entry>> asked;  // the first one is being read
    };

public:
    using Read = std::function<Outcome<T>()>;

    class Request {
    public:
        // The answer, or Unavailable once the time limit has passed; nullopt: not yet.
        std::optional<Outcome<T>> poll() const {
            std::lock_guard<std::mutex> lk(drive_->mu);
            if (entry_->answer) return entry_->answer;
            if (Clock::now() < until_) return std::nullopt;
            return Outcome<T>::unavailable("the disk does not answer");
        }

    private:
        friend class DriveReads;
        Request(std::shared_ptr<Drive> d, std::shared_ptr<Entry> e, Clock::time_point until)
            : drive_(std::move(d)), entry_(std::move(e)), until_(until) {}
        std::shared_ptr<Drive> drive_;
        std::shared_ptr<Entry> entry_;
        Clock::time_point until_;
    };

    explicit DriveReads(std::chrono::milliseconds max_wait) : max_wait_(max_wait) {}

    // `read` runs on a detached thread and may never return: it holds only what it shares. A request that finds the same
    // `what` waiting or being read on this drive shares its answer. `first`: before all that wait, so that only the read
    // in progress delays it.
    Request begin(const std::string& drive, const std::string& what, Read read, bool first = false) {
        std::shared_ptr<Drive> d;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto& slot = drives_[drive];
            if (!slot) slot = std::make_shared<Drive>();
            d = slot;
        }
        const auto now = Clock::now(), until = now + max_wait_;
        std::lock_guard<std::mutex> lk(d->mu);
        auto& asked = d->asked;
        for (auto& e : asked)
            if (e->what == what) {
                e->until = until;
                return Request(d, e, until);
            }
        auto e = std::make_shared<Entry>(Entry{what, std::move(read), until, std::nullopt});
        if (!asked.empty()) {  // those nobody waits for any more go, so that a stuck drive piles up nothing
            asked.erase(std::remove_if(asked.begin() + 1, asked.end(), [&](const auto& w) { return w->until <= now; }), asked.end());
            asked.insert(first ? asked.begin() + 1 : asked.end(), e);
            return Request(d, e, until);
        }
        asked.push_back(e);
        try {
            std::thread([d] { run(*d); }).detach();
        } catch (const std::exception&) {
            asked.clear();
            e->answer = Outcome<T>::unavailable("the disk could not be read (no thread)");
        }
        return Request(d, e, until);
    }

private:
    static void run(Drive& d) {
        std::unique_lock<std::mutex> lk(d.mu);
        while (!d.asked.empty()) {
            const auto e = d.asked.front();
            if (Clock::now() < e->until) {
                lk.unlock();
                auto a = Outcome<T>::unavailable("the disk could not be read");
                try {
                    a = e->read();
                } catch (...) {  // nothing may leave a thread: it would end NOVA
                }
                lk.lock();
                e->answer = std::move(a);
            }
            d.asked.pop_front();
        }
    }

    const std::chrono::milliseconds max_wait_;
    std::mutex mu_;
    std::map<std::string, std::shared_ptr<Drive>> drives_;
};

}  // namespace nova::hen
