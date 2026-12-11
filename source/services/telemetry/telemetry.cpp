// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/telemetry.hpp"

using nlohmann::json;

namespace nova::hen {

TelemetryService::TelemetryService(ITelemetryProvider& provider, const IClock& clock, std::function<int()> connections)
    : provider_(provider), clock_(clock), connections_(std::move(connections)), started_mono_(clock.mono_ms()) {}

std::vector<Metric> TelemetryService::metrics() const {
    const std::int64_t now = clock_.wall_ms();
    std::vector<Metric> out{
        {"nova.uptime_ms", static_cast<double>(clock_.mono_ms() - started_mono_), "ms", now, MetricQuality::Measured, "nova"},
        {"nova.bridge.connections", static_cast<double>(connections_ ? connections_() : 0), "count", now,
         MetricQuality::Measured, "nova"}};
    auto s = provider_.sample();
    if (s) {
        for (const auto& m : s.value()) out.push_back(m);
    } else {
        out.push_back({"provider.status", std::nullopt, "", now, MetricQuality::Unavailable,
                       std::string("provider:") + to_string(s.code())});
    }
    return out;
}

json TelemetryService::to_json(const Metric& m) {
    return {{"id", m.id},
            {"value", m.value ? json(*m.value) : json()},
            {"unit", m.unit},
            {"ts", iso8601(m.ts_ms)},
            {"quality", to_string(m.quality)},
            {"source", m.source}};
}

}  // namespace nova::hen
