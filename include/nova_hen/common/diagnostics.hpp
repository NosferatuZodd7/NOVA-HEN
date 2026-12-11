// SPDX-License-Identifier: GPL-3.0-or-later
// Health checks, redacted log access and diagnostic reports.
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/common/jobs.hpp"
#include "nova_hen/common/logging.hpp"

namespace nova::hen {

enum class HealthStatus { Ok, Degraded, Failing };
const char* to_string(HealthStatus s);

struct HealthCheck {
    std::string id;
    HealthStatus status = HealthStatus::Ok;
    std::string message;
};

class DiagnosticsManager {
public:
    using CheckFn = std::function<HealthCheck()>;
    using ReportSection = std::function<nlohmann::json()>;
    DiagnosticsManager(Logger& log, const IClock& clock, std::string report_dir);

    void add_check(CheckFn fn);
    void add_report_section(std::string name, ReportSection fn);
    // {status, checks[]}; overall = worst check.
    nlohmann::json health() const;
    HealthStatus overall() const;
    // {items:[...], next_cursor?}; cursor is the last seq returned.
    nlohmann::json logs(const std::string& cursor, std::size_t limit, LogLevel min) const;
    // Job body for diagnostics.getReport: writes a JSON report into report_dir.
    Outcome<nlohmann::json> write_report(JobContext& ctx) const;

private:
    Logger& log_;
    const IClock& clock_;
    std::string report_dir_;
    mutable std::mutex mu_;
    std::vector<CheckFn> checks_;
    std::vector<std::pair<std::string, ReportSection>> sections_;
};

}  // namespace nova::hen
