// SPDX-License-Identifier: GPL-3.0-or-later
// Detects which homebrew-environment provider NOVA runs on and which target
// profile applies. Firmware 11.00 targets are tracked separately per console;
// no target is hardware-validated yet.
#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

struct CompatibilityReport {
    std::string platform;        // from IPlatformInfo
    std::string firmware;        // empty when unknown
    std::string firmware_status; // ok | unsupported | unavailable | ...
    HenInfo provider;            // from IHenProvider; id "unknown" on failure
    std::string target;          // "ps4-11.00", "ps5-11.00", "host-simulated", "unlisted"
    std::string validation;      // "simulated" | "hardware-unverified"
    std::vector<std::string> notes;
};

CompatibilityReport detect_compatibility(const IPlatformInfo& info, const IHenProvider& hen);
nlohmann::json to_json(const CompatibilityReport& r);

}  // namespace nova::hen
