// SPDX-License-Identifier: GPL-3.0-or-later
// Per-connection token bucket (20 req/s, burst 40), per-address failed
// login limiter (5 per minute) and the limits on what appears on the TV.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "nova_hen/core/clock.hpp"

namespace nova::hen::bridge {

class TokenBucket {
public:
    TokenBucket(double rate_per_s = 20, double burst = 40) : rate_(rate_per_s), burst_(burst), tokens_(burst) {}
    // Returns 0 if a token was taken, else the ms until one is available.
    std::int64_t take(std::int64_t now_ms);

private:
    double rate_, burst_, tokens_;
    std::int64_t last_ms_ = -1;
};

class FailedLoginLimiter {
public:
    FailedLoginLimiter(int max_failures = 5, std::int64_t window_ms = 60'000) : max_(max_failures), window_(window_ms) {}
    // 0 if the address may try, else ms until it may.
    std::int64_t blocked_for(const std::string& address, std::int64_t now_ms);
    void record_failure(const std::string& address, std::int64_t now_ms);

private:
    void prune(std::deque<std::int64_t>& d, std::int64_t now_ms) const;
    int max_;
    std::int64_t window_;
    std::mutex mu_;
    std::map<std::string, std::deque<std::int64_t>> failures_;
};

// At most `per_key` of one key and `total` of all in any `window_ms`; so it never holds more than `total` entries.
// Not thread-safe: the owner's lock covers it.
class WindowLimiter {
public:
    WindowLimiter(std::size_t per_key, std::size_t total, std::int64_t window_ms) : per_key_(per_key), total_(total), window_(window_ms) {}
    // 0 when one more was counted, else the ms until one may be.
    std::int64_t take(const std::string& key, std::int64_t now_ms);
    void give_back(const std::string& key, std::int64_t taken_ms);

private:
    std::size_t per_key_, total_;
    std::int64_t window_;
    std::deque<std::pair<std::string, std::int64_t>> taken_;
};

}  // namespace nova::hen::bridge
