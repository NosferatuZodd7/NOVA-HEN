// SPDX-License-Identifier: GPL-3.0-or-later
// Injectable clock so expiry, rate limits and deadlines are testable.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

namespace nova::hen {

class IClock {
public:
    virtual ~IClock() = default;
    virtual std::int64_t mono_ms() const = 0;  // monotonic, for expiry/limits
    virtual std::int64_t wall_ms() const = 0;  // UNIX epoch ms, for timestamps
};

class SystemClock final : public IClock {
public:
    std::int64_t mono_ms() const override {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }
    std::int64_t wall_ms() const override {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    }
};

class ManualClock final : public IClock {
public:
    std::int64_t mono_ms() const override { return now_; }
    std::int64_t wall_ms() const override { return 1'800'000'000'000 + now_; }
    void advance(std::int64_t ms) { now_ += ms; }

private:
    std::atomic<std::int64_t> now_{1'000'000};
};

// "2026-12-11T10:00:00.000Z"
std::string iso8601(std::int64_t wall_ms);

}  // namespace nova::hen
