// SPDX-License-Identifier: GPL-3.0-or-later
// PROTOCOL.md Appendix B bounds for the lists that are returned whole.
#pragma once

#include <cstddef>
#include <string>

#include <nlohmann/json.hpp>

namespace nova::hen {

constexpr std::size_t kMaxListItemBytes = 2048;  // one item of an unpaginated list, as JSON
constexpr std::size_t kMaxJobs = 100;
constexpr std::size_t kMaxPlugins = 64;
constexpr std::size_t kMaxProfiles = 32;
constexpr std::size_t kMaxNotifications = 100;

inline bool fits_list_item(const nlohmann::json& item) {
    return item.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).size() <= kMaxListItemBytes;
}

// At most max_bytes of s, cut on a UTF-8 character boundary.
inline std::string clip_utf8(std::string s, std::size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    std::size_t n = max_bytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    s.resize(n);
    return s;
}

}  // namespace nova::hen
