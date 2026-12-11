// SPDX-License-Identifier: GPL-3.0-or-later
// Structured logger: levels, component ids, correlation ids, a size-capped
// rotating file and an in-memory ring for diagnostics. Messages are redacted
// before they are stored anywhere.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "nova_hen/core/clock.hpp"

namespace nova::hen {

enum class LogLevel { Trace = 0, Debug, Info, Warn, Error };
const char* to_string(LogLevel l);
std::optional<LogLevel> parse_log_level(std::string_view s);

struct LogRecord {
    std::int64_t seq = 0;
    std::int64_t ts_ms = 0;
    LogLevel level = LogLevel::Info;
    std::string component;
    std::string correlation_id;
    std::string message;
};

// Masks values of secret-like keys (secret, proof, mac, token, password, key,
// code, nonce) and any run of 32+ hex digits.
std::string redact(std::string_view text);

class Logger {
public:
    struct Options {
        LogLevel min_level = LogLevel::Info;
        std::string file_path;  // empty = no file sink
        std::size_t max_file_bytes = 1 << 20;
        int max_files = 3;  // rotated files kept: path.1 .. path.N
        std::size_t ring_capacity = 2000;
        bool echo_stderr = false;
    };
    Logger(Options opts, const IClock& clock);

    void log(LogLevel level, std::string_view component, std::string_view message,
             std::string_view correlation_id = {});
    void set_level(LogLevel l);
    LogLevel level() const;
    // Records with seq > after_seq and level >= min, oldest first, at most `limit`.
    std::vector<LogRecord> recent(std::int64_t after_seq, std::size_t limit, LogLevel min) const;

private:
    void write_file_locked(const std::string& line);
    Options opts_;
    const IClock& clock_;
    mutable std::mutex mu_;
    std::deque<LogRecord> ring_;
    std::int64_t next_seq_ = 1;
    std::size_t file_bytes_ = 0;
};

}  // namespace nova::hen
