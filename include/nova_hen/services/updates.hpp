// SPDX-License-Identifier: GPL-3.0-or-later
// Transactional staging of NOVA's own update packages, confined to
// <data>/updates: stage -> verify SHA-256 + manifest -> atomic rename -> keep previous.
#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/common/jobs.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class UpdateStager {
public:
    UpdateStager(std::string data_dir, IUpdateProvider& provider, EventBus& bus);
    // `package` is a directory name inside <data>/updates/inbox containing
    // manifest.json {"name":"nova-hen","version":"x.y.z","files":[{"path","sha256","size"}]}.
    Outcome<nlohmann::json> stage(const std::string& package, JobContext* ctx = nullptr);
    Status rollback();  // previous -> current
    std::string updates_dir() const { return dir_; }

private:
    std::string dir_;
    IUpdateProvider& provider_;
    EventBus& bus_;
};

}  // namespace nova::hen
