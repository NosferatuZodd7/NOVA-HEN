// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/diagnostics.hpp"

#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

const char* to_string(HealthStatus s) {
    return s == HealthStatus::Ok ? "ok" : s == HealthStatus::Degraded ? "degraded" : "failing";
}

DiagnosticsManager::DiagnosticsManager(Logger& log, const IClock& clock, std::string report_dir)
    : log_(log), clock_(clock), report_dir_(std::move(report_dir)) {}

void DiagnosticsManager::add_check(CheckFn fn) {
    std::lock_guard<std::mutex> lk(mu_);
    checks_.push_back(std::move(fn));
}

void DiagnosticsManager::add_report_section(std::string name, ReportSection fn) {
    std::lock_guard<std::mutex> lk(mu_);
    sections_.push_back({std::move(name), std::move(fn)});
}

json DiagnosticsManager::health() const {
    std::vector<CheckFn> checks;
    {
        std::lock_guard<std::mutex> lk(mu_);
        checks = checks_;
    }
    HealthStatus worst = HealthStatus::Ok;
    json arr = json::array();
    for (auto& fn : checks) {
        HealthCheck c = fn();
        if (static_cast<int>(c.status) > static_cast<int>(worst)) worst = c.status;
        arr.push_back({{"id", c.id}, {"status", to_string(c.status)}, {"message", redact(c.message)}});
    }
    return {{"status", to_string(worst)}, {"checks", arr}};
}

HealthStatus DiagnosticsManager::overall() const {
    std::string s = health()["status"];
    return s == "ok" ? HealthStatus::Ok : s == "degraded" ? HealthStatus::Degraded : HealthStatus::Failing;
}

json DiagnosticsManager::logs(const std::string& cursor, std::size_t limit, LogLevel min) const {
    std::int64_t after = 0;
    if (!cursor.empty()) {
        try {
            after = std::stoll(cursor);
        } catch (...) {
            after = 0;
        }
    }
    auto recs = log_.recent(after, limit + 1, min);
    json items = json::array();
    for (std::size_t i = 0; i < recs.size() && i < limit; ++i) {
        const auto& r = recs[i];
        items.push_back({{"seq", r.seq},
                         {"ts", iso8601(r.ts_ms)},
                         {"level", to_string(r.level == LogLevel::Trace ? LogLevel::Debug : r.level)},  // Appendix B
                         {"component", r.component},
                         {"source", r.component},
                         {"correlation_id", r.correlation_id},
                         {"message", r.message}});  // already redacted at log time
    }
    json out = {{"items", items}};
    if (recs.size() > limit) out["next_cursor"] = std::to_string(recs[limit - 1].seq);
    return out;
}

Outcome<json> DiagnosticsManager::write_report(JobContext& ctx) const {
    std::vector<std::pair<std::string, ReportSection>> sections;
    {
        std::lock_guard<std::mutex> lk(mu_);
        sections = sections_;
    }
    json report = {{"generated_at", iso8601(clock_.wall_ms())}, {"health", health()}};
    double step = 1.0 / static_cast<double>(sections.size() + 2);
    double p = step;
    ctx.progress(p, "health");
    for (auto& [name, fn] : sections) {
        if (ctx.cancelled()) return Outcome<json>::unavailable("cancelled");
        report[name] = fn();
        p += step;
        ctx.progress(p, name);
    }
    report["logs"] = logs("", 200, LogLevel::Info)["items"];
    const std::string file = "report-" + std::to_string(clock_.wall_ms()) + ".json";
    // Report text goes through redact() once more as defence in depth.
    const std::string text = redact(report.dump(2));
    Status s = write_file_atomic(report_dir_ + "/" + file, text);
    if (!s) return Outcome<json>::from(s);
    return Outcome<json>::ok({{"file", file}, {"bytes", text.size()}, {"health", report["health"]["status"]}});
}

}  // namespace nova::hen
