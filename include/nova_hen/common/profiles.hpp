// SPDX-License-Identifier: GPL-3.0-or-later
// NOVA-owned config profiles. Applying is transactional: snapshot the current
// config, write the new one, run the apply hook, and restore the snapshot if
// any step fails. Profiles may only touch a small allow-list of keys
// (never bridge or security settings).
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nova_hen/common/config.hpp"
#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

struct Profile {
    std::string id;
    std::string name;
    std::string description;
    nlohmann::json settings = nlohmann::json::object();  // e.g. {"logging":{"level":"debug"}}
};

class ProfileManager {
public:
    // Hook that makes a config live (logger level, telemetry rate...). A failure rolls back.
    using ApplyHook = std::function<Status(const Config&)>;
    ProfileManager(ConfigStore& store, std::string profiles_dir, ApplyHook hook);

    Status load();  // reads <dir>/*.json; built-in "default" always exists
    std::vector<Profile> list() const;
    Outcome<Profile> get(const std::string& id) const;
    std::string active() const;
    Status apply(const std::string& id);
    Status reset() { return apply("default"); }
    // Allow-list check, exposed for tests.
    static bool settings_allowed(const nlohmann::json& settings, std::string* why);

private:
    ConfigStore& store_;
    std::string dir_;
    ApplyHook hook_;
    mutable std::mutex mu_;
    std::vector<Profile> profiles_;
    std::string active_ = "default";
};

}  // namespace nova::hen
