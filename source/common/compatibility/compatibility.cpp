// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/compatibility.hpp"

namespace nova::hen {

namespace {
// Firmware 11.00 is the first target for each console, tracked separately.
// Nothing here has been validated on hardware.
bool is_fw_1100(const std::string& fw) {
    return fw.rfind("11.00", 0) == 0 || fw.rfind("11.000", 0) == 0 || fw.rfind("0x1100", 0) == 0;
}
}  // namespace

CompatibilityReport detect_compatibility(const IPlatformInfo& info, const IHenProvider& hen) {
    CompatibilityReport r;
    r.platform = info.platform_id();
    auto fw = info.firmware_version();
    r.firmware_status = to_string(fw.code());
    if (fw) r.firmware = fw.value();
    auto h = hen.info();
    if (h) {
        r.provider = h.value();
    } else {
        r.provider.id = "unknown";
        r.provider.name = "unknown";
        r.notes.push_back("homebrew environment provider not identified: " + h.message());
    }
    if (r.platform == "host") {
        r.target = "host-simulated";
        r.validation = "simulated";
        r.notes.push_back("host platform: all console data comes from fixtures");
    } else if ((r.platform == "ps4" || r.platform == "ps5") && fw && is_fw_1100(r.firmware)) {
        r.target = r.platform + "-11.00";
        r.validation = "hardware-unverified";
    } else {
        r.target = "unlisted";
        r.validation = "hardware-unverified";
        r.notes.push_back("firmware not in the target list; capabilities are still taken from the provider");
    }
    return r;
}

nlohmann::json to_json(const CompatibilityReport& r) {
    return {{"platform", r.platform},
            {"firmware", r.firmware.empty() ? nlohmann::json() : nlohmann::json(r.firmware)},
            {"firmware_status", r.firmware_status},
            {"provider",
             {{"id", r.provider.id},
              {"name", r.provider.name},
              {"version", r.provider.version},
              {"features", r.provider.features},
              {"simulated", r.provider.simulated}}},
            {"target", r.target},
            {"validation", r.validation},
            {"notes", r.notes}};
}

}  // namespace nova::hen
