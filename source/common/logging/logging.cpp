// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/logging.hpp"

#include "nova_hen/common/fs.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>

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

namespace {

bool word_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
bool space_char(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool hex_char(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

bool ends_with_secret_key(std::string_view w) {
    static const char* const kKeys[] = {"secret", "proof", "mac", "token", "password", "passwd", "key", "code", "nonce"};
    for (const char* k : kKeys) {
        const std::size_t n = std::strlen(k);
        if (w.size() < n) continue;
        bool same = true;
        for (std::size_t i = 0; i < n && same; ++i) same = std::tolower(static_cast<unsigned char>(w[w.size() - n + i])) == k[i];
        if (same) return true;
    }
    return false;
}

}  // namespace

// A linear scanner (no regex engine on log text, which holds client-chosen names), with the result of
//   ("?[A-Za-z_]*(secret|proof|mac|token|password|passwd|key|code|nonce)"?\s*[:=]\s*)("[^"]*"|[^\s,;}&]+)
// (case-insensitive) replaced by $1"[redacted]", then of [0-9a-fA-F]{32,} replaced by [redacted-hex].
std::string redact(std::string_view text) {
    std::string out;
    const std::size_t n = text.size();
    for (std::size_t i = 0; i < n;) {
        // A key is a whole run of [A-Za-z_] (the character after it is never one), maybe after a quote.
        const std::size_t w = text[i] == '"' ? i + 1 : i;
        std::size_t e = w;
        while (e < n && word_char(text[e])) ++e;
        if (e == w) {
            out += text[i++];
            continue;
        }
        std::size_t p = e;
        if (ends_with_secret_key(text.substr(w, e - w))) {
            if (p < n && text[p] == '"') ++p;
            while (p < n && space_char(text[p])) ++p;
            if (p < n && (text[p] == ':' || text[p] == '=')) {
                ++p;
                while (p < n && space_char(text[p])) ++p;
                std::size_t v = p;
                if (v < n && text[v] == '"' && text.find('"', v + 1) != std::string_view::npos) v = text.find('"', v + 1) + 1;
                else
                    while (v < n && !space_char(text[v]) && text[v] != ',' && text[v] != ';' && text[v] != '}' && text[v] != '&') ++v;
                if (v > p) {
                    out.append(text, i, p - i);
                    out += "\"[redacted]\"";
                    i = v;
                    continue;
                }
            }
        }
        out.append(text, i, e - i);  // no start inside this run can match either
        i = e;
    }
    std::string done;
    for (std::size_t i = 0; i < out.size();) {
        std::size_t e = i;
        while (e < out.size() && hex_char(out[e])) ++e;
        if (e - i >= 32) done += "[redacted-hex]";
        else done.append(out, i, std::max<std::size_t>(e - i, 1));
        i = std::max(e, i + 1);
    }
    return done;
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
