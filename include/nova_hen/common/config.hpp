// SPDX-License-Identifier: GPL-3.0-or-later
// Versioned NOVA configuration with validation, migration and safe defaults.
#pragma once

#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

constexpr int kConfigSchemaVersion = 2;

struct Config {
    int schema_version = kConfigSchemaVersion;
    struct Bridge {
        int port = 7710;
        bool lan_enabled = false;          // opt-in; otherwise bind 127.0.0.1
        std::string lan_bind_address = "0.0.0.0";
        int max_connections = 8;
    } bridge;
    struct Logging {
        std::string level = "info";
        int max_file_bytes = 1 << 20;
        int max_files = 3;
    } logging;
    struct Security {
        int pairing_ttl_s = 120;
        int pairing_max_attempts = 3;
        int session_ttl_s = 3600;
    } security;
    struct Plugins {
        bool autoload = true;
        int quarantine_after_failures = 3;
    } plugins;
    struct Telemetry {
        int poll_interval_ms = 1000;
    } telemetry;
    // Draft 1.2 functions (nova-sdk PROTOCOL.md §10), each off until set here: none has passed a hardware test.
    struct Features {
        bool notify = false;           // console.notify (§10.3)
        bool screen_approval = false;  // privileged scopes approved by a code shown on the screen only (§10.4)
        bool files = false;            // files.* on a console (§10.1); the simulated host follows its fixture
        bool discovery = false;        // discovery.probe on a console (§10.5); the host follows its fixture
        bool disk_space = false;       // storage.getSpace (§10.6)
        bool remote_play = false;      // remoteplay.* (§10.8)
    } features;

    // Address the Bridge binds to: loopback unless LAN access was opted in.
    std::string bind_address() const { return bridge.lan_enabled ? bridge.lan_bind_address : "127.0.0.1"; }
};

nlohmann::json config_to_json(const Config& c);

struct ConfigParse {
    Config config;
    std::vector<std::string> warnings;  // invalid values replaced by safe defaults
    bool migrated = false;
};
// Migrates older schema versions, validates every field and falls back to the
// default for anything invalid. Unknown keys are ignored with a warning.
ConfigParse parse_config(nlohmann::json j);
// Strict variant used by profiles: any invalid value is an error.
Outcome<Config> parse_config_strict(const nlohmann::json& j);

// Thread-safe holder of the active config and its file.
class ConfigStore {
public:
    explicit ConfigStore(std::string path);
    // Missing file -> defaults written; unreadable/corrupt -> Unavailable (caller may recover).
    Outcome<ConfigParse> load();
    Config get() const;
    Status save(const Config& c);
    const std::string& path() const { return path_; }

private:
    std::string path_;
    mutable std::mutex mu_;
    Config current_;
};

}  // namespace nova::hen
