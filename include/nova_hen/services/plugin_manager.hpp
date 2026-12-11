// SPDX-License-Identifier: GPL-3.0-or-later
// Plugin health: identity/version, load result, consecutive-failure count and
// quarantine. Plugins run without in-process isolation; quarantine only stops
// NOVA from loading a plugin that keeps failing.
#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

struct PluginRecord {
    PluginDescriptor descriptor;
    bool enabled = true;
    bool quarantined = false;
    int consecutive_failures = 0;
    std::string last_result = "not_loaded";  // not_loaded | loaded | failed | skipped_*
    std::string last_error;
};

class PluginManager {
public:
    PluginManager(IPluginProvider& provider, EventBus& bus, std::string state_path, int quarantine_after);

    // Discover and load enabled, non-quarantined plugins (autoload=false only discovers).
    Status refresh(bool autoload);
    std::vector<PluginRecord> list() const;
    Outcome<PluginRecord> get(const std::string& id) const;
    // Persisted; takes effect on next load. Enabling clears quarantine (explicit user action).
    Status set_enabled(const std::string& id, bool enabled);
    void set_quarantine_threshold(int n);
    static nlohmann::json to_json(const PluginRecord& r);
    static nlohmann::json health_json(const PluginRecord& r);

private:
    void persist_locked();
    IPluginProvider& provider_;
    EventBus& bus_;
    std::string state_path_;
    int quarantine_after_;
    mutable std::mutex mu_;
    std::map<std::string, PluginRecord> plugins_;
};

}  // namespace nova::hen
