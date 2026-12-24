// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/rate_limiter.hpp"

#include <algorithm>
#include <cmath>

namespace nova::hen::bridge {

std::int64_t TokenBucket::take(std::int64_t now_ms) {
    if (last_ms_ >= 0) tokens_ = std::min(burst_, tokens_ + (now_ms - last_ms_) * rate_ / 1000.0);
    last_ms_ = now_ms;
    if (tokens_ >= 1.0) {
        tokens_ -= 1.0;
        return 0;
    }
    return static_cast<std::int64_t>(std::ceil((1.0 - tokens_) * 1000.0 / rate_));
}

void FailedLoginLimiter::prune(std::deque<std::int64_t>& d, std::int64_t now_ms) const {
    while (!d.empty() && now_ms - d.front() >= window_) d.pop_front();
}

std::int64_t FailedLoginLimiter::blocked_for(const std::string& address, std::int64_t now_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = failures_.find(address);
    if (it == failures_.end()) return 0;
    prune(it->second, now_ms);
    if (static_cast<int>(it->second.size()) < max_) return 0;
    return window_ - (now_ms - it->second.front());
}

void FailedLoginLimiter::record_failure(const std::string& address, std::int64_t now_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    if (failures_.size() > 4096) failures_.clear();  // bound memory under address churn
    auto& d = failures_[address];
    prune(d, now_ms);
    d.push_back(now_ms);
}

std::int64_t WindowLimiter::take(const std::string& key, std::int64_t now_ms) {
    auto left = [&](const auto& t) { return t.second + window_ - now_ms; };
    while (!taken_.empty() && left(taken_.front()) <= 0) taken_.pop_front();
    std::int64_t wait = taken_.size() >= total_ ? left(taken_.front()) : 0;
    std::size_t own = 0;
    for (auto t = taken_.rbegin(); t != taken_.rend(); ++t)
        if (t->first == key && ++own == per_key_) wait = std::max(wait, left(*t));
    if (wait == 0) taken_.emplace_back(key, now_ms);
    return wait;
}

void WindowLimiter::give_back(const std::string& key, std::int64_t taken_ms) {
    auto t = std::find(taken_.begin(), taken_.end(), std::pair(key, taken_ms));
    if (t != taken_.end()) taken_.erase(t);
}

}  // namespace nova::hen::bridge
