// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/logging.hpp"

#include <cstdio>
#include <filesystem>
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
        std::error_code ec;
        auto p = std::filesystem::path(opts_.file_path);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        file_bytes_ = std::filesystem::exists(p, ec) ? std::filesystem::file_size(p, ec) : 0;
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
        std::error_code ec;
        const std::string& base = opts_.file_path;
        std::filesystem::remove(base + "." + std::to_string(opts_.max_files), ec);
        for (int i = opts_.max_files - 1; i >= 1; --i)
            std::filesystem::rename(base + "." + std::to_string(i), base + "." + std::to_string(i + 1), ec);
        if (opts_.max_files >= 1) std::filesystem::rename(base, base + ".1", ec);
        else std::filesystem::remove(base, ec);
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
