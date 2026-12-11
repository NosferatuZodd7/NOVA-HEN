// SPDX-License-Identifier: GPL-3.0-or-later
// Telemetry: provider metrics plus NOVA's own metrics. Every metric carries a
// quality: measured, estimated or unavailable. Nothing is invented.
#pragma once

#include <functional>
#include <vector>

#include "nova_hen/core/clock.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class TelemetryService {
public:
    TelemetryService(ITelemetryProvider& provider, const IClock& clock, std::function<int()> connection_count);
    // Always succeeds for NOVA's own metrics; a provider failure is reported as
    // an "unavailable" metric and the provider status.
    std::vector<Metric> metrics() const;
    static nlohmann::json to_json(const Metric& m);

private:
    ITelemetryProvider& provider_;
    const IClock& clock_;
    std::function<int()> connections_;
    std::int64_t started_mono_;
};

}  // namespace nova::hen
