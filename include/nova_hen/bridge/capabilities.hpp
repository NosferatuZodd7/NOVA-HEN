// SPDX-License-Identifier: GPL-3.0-or-later
// Capability manifest built from what the active providers declare
// (ProviderSupport), never inferred from the platform name.
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nova/protocol/scopes.hpp>
#include <nova/protocol/types.hpp>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen::bridge {

class CapabilityRegistry {
public:
    // `live`: capabilities whose support is asked at every lookup (draft 1.2 files.read, klog.read).
    using Live = std::map<std::string, std::function<ProviderSupport()>>;
    explicit CapabilityRegistry(const Platform& platform, Live live = {});
    void refresh();  // re-reads provider declarations
    std::optional<nova::protocol::Capability> find(const std::string& id) const;
    nlohmann::json manifest(nova::protocol::ScopeSet granted) const;

private:
    const Platform& platform_;
    mutable std::mutex mu_;
    std::vector<nova::protocol::Capability> caps_;
    Live live_;
    void apply_live(nova::protocol::Capability& c) const;
};

}  // namespace nova::hen::bridge
