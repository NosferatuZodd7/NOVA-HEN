// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/logging.hpp"

#include "nova_hen/common/fs.hpp"

#include <cstdio>
#include <fstream>
#include <regex>

namespace nova::hen {

const char* to_string(LogLevel l) {
    switch (l) {
        case LogLevel::Trace: return "trace";
        case LogLevel::Debug: return "debug";
        case LogLevel::Info: return "info";
        case LogLevel::Warn: return "warn";
        case LogLevel::Error: return "error";
    }
    return "info";
}

std::optional<LogLevel> parse_log_level(std::string_view s) {
    for (LogLevel l : {LogLevel::Trace, LogLevel::Debug, LogLevel::Info, LogLevel::Warn, LogLevel::Error})
        if (s == to_string(l)) return l;
    return std::nullopt;
}

std::string redact(std::string_view text) {
    // key=value, key: value and "key":"value" forms for secret-like keys.
    static const std::regex kv(
        R"re(("?[A-Za-z_]*(secret|proof|mac|token|password|passwd|key|code|nonce)"?\s*[:=]\s*)("[^"]*"|[^\s,;}&]+))re",
        std::regex::icase);
    static const std::regex hex(R"([0-9a-fA-F]{32,})");
    std::string out = std::regex_replace(std::string(text), kv, "$1\"[redacted]\"");
    return std::regex_replace(out, hex, "[redacted-hex]");
}

Logger::Logger(Options opts, const IClock& clock) : opts_(std::move(opts)), clock_(clock) {
    if (!opts_.file_path.empty()) {
        const std::string parent = parent_dir(opts_.file_path);
        if (!parent.empty()) (void)make_dirs(parent);
        auto size = file_size(opts_.file_path);
        file_bytes_ = size ? static_cast<std::size_t>(size.value()) : 0;
    }
}

void Logger::set_level(LogLevel l) {
    std::lock_guard<std::mutex> lk(mu_);
    opts_.min_level = l;
}

LogLevel Logger::level() const {
    std::lock_guard<std::mutex> lk(mu_);
    return opts_.min_level;
}

void Logger::log(LogLevel level, std::string_view component, std::string_view message,
                 std::string_view correlation_id) {
    std::lock_guard<std::mutex> lk(mu_);
    if (level < opts_.min_level) return;
    LogRecord r;
    r.seq = next_seq_++;
    r.ts_ms = clock_.wall_ms();
    r.level = level;
    r.component = std::string(component);
    r.correlation_id = std::string(correlation_id);
    r.message = redact(message);
    std::string line = iso8601(r.ts_ms) + " " + to_string(level) + " [" + r.component + "]";
    if (!r.correlation_id.empty()) line += " (" + r.correlation_id + ")";
    line += " " + r.message + "\n";
    if (opts_.echo_stderr) std::fputs(line.c_str(), stderr);
    if (!opts_.file_path.empty()) write_file_locked(line);
    ring_.push_back(std::move(r));
    while (ring_.size() > opts_.ring_capacity) ring_.pop_front();
}

void Logger::write_file_locked(const std::string& line) {
    if (file_bytes_ + line.size() > opts_.max_file_bytes) {
        const std::string& base = opts_.file_path;
        std::remove((base + "." + std::to_string(opts_.max_files)).c_str());
        for (int i = opts_.max_files - 1; i >= 1; --i)
            std::rename((base + "." + std::to_string(i)).c_str(), (base + "." + std::to_string(i + 1)).c_str());
        if (opts_.max_files >= 1) std::rename(base.c_str(), (base + ".1").c_str());
        else std::remove(base.c_str());
        file_bytes_ = 0;
    }
    std::ofstream out(opts_.file_path, std::ios::app | std::ios::binary);
    if (!out) return;  // logging must never take the service down
    out << line;
    file_bytes_ += line.size();
}

std::vector<LogRecord> Logger::recent(std::int64_t after_seq, std::size_t limit, LogLevel min) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<LogRecord> out;
    for (const auto& r : ring_) {
        if (r.seq <= after_seq || r.level < min) continue;
        out.push_back(r);
        if (out.size() >= limit) break;
    }
    return out;
}

}  // namespace nova::hen
