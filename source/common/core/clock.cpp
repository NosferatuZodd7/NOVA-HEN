// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/core/clock.hpp"

#include <cstdio>
#include <ctime>

namespace nova::hen {

std::string iso8601(std::int64_t wall_ms) {
    std::time_t secs = static_cast<std::time_t>(wall_ms / 1000);
    std::tm tm{};
    gmtime_r(&secs, &tm);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(wall_ms % 1000));
    return buf;
}

}  // namespace nova::hen
