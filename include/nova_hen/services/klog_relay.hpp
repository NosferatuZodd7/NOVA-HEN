// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10.2; not released, needs hardware test): a TCP client of the
// activator's klog service on 127.0.0.1 feeding a bounded ring of lines, each redacted (v1) before it is kept. It never opens the kernel log
// device, so it takes no lines away from the user's own tools. It starts on the first klog.read that
// passed the scope check, so on a console, where READ_KERNEL_LOG is never granted today, it never runs.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "nova_hen/core/clock.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class KlogRelay {
public:
    struct Options {
        std::size_t capacity = 2000;  // lines kept; the oldest are dropped (and counted as lost)
        std::size_t max_line = 4096;  // bytes of a line kept before redaction (which leaves at most 256 code points)
        std::int64_t retry_ms = 5000;  // reconnect interval while the service is off
    };
    // `provider` may be null (unsupported).
    KlogRelay(IKlogProvider* provider, const IClock& clock, Options o);
    KlogRelay(IKlogProvider* provider, const IClock& clock) : KlogRelay(provider, clock, Options{}) {}
    ~KlogRelay();

    // available: not started yet (it connects on first use), or connected to the service.
    ProviderSupport support() const;
    // Starts the client if needed and waits up to `wait_ms` for a connection; true when connected.
    bool ensure_connected(std::int64_t wait_ms);
    void stop();

    // "<run>.<seq>" of this run, not past the newest line -> the sequence number; otherwise nullopt.
    std::optional<std::uint64_t> parse_cursor(const std::string& cursor) const;
    // {items:[{ts,text}], next_cursor, lost}; Unavailable while not connected.
    Outcome<nlohmann::json> read(std::optional<std::uint64_t> from, std::size_t limit) const;

    void feed(const char* data, std::size_t n);  // bytes from the service; public for tests

private:
    void run();
    void push_line(std::string line);

    IKlogProvider* provider_;
    const IClock& clock_;
    Options o_;
    std::string run_id_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    struct Line {
        std::uint64_t seq;
        std::int64_t ts_ms;
        std::string text;
    };
    std::deque<Line> ring_;
    std::uint64_t next_seq_ = 0;
    std::uint64_t attempts_ = 0;  // connection attempts so far
    std::string partial_;
    bool started_ = false, connected_ = false, stopping_ = false;
    std::thread thread_;
};

}  // namespace nova::hen
