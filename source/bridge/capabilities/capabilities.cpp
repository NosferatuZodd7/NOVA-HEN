// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/capabilities.hpp"

#include <nova/protocol/methods.hpp>

namespace nova::hen::bridge {

namespace P = nova::protocol;

namespace {
// Events NOVA itself emits on every platform. Only events with a publish site belong here:
// system.health_changed has none (apps poll system.getHealth).
const char* kNovaEvents[] = {"hello", "device.connected", "device.disconnected", "session.started", "session.ended",
                             "plugin.loaded", "plugin.failed", "system.warning",
                             "job.started", "job.progress", "job.completed", "job.failed", "job.cancelled",
                             "update.completed"};
}  // namespace

CapabilityRegistry::CapabilityRegistry(const Platform& platform, Live live) : platform_(platform), live_(std::move(live)) {
    refresh();
}

void CapabilityRegistry::apply_live(P::Capability& c) const {
    auto it = live_.find(c.id);
    if (it == live_.end()) return;
    ProviderSupport s = it->second();
    c.supported = s.supported;
    c.available = s.supported && s.available;
    c.limitations = s.limitations;
    c.version = "1.2";  // draft: nova-sdk PROTOCOL.md §10
}

void CapabilityRegistry::refresh() {
    const std::string platform_id = platform_.info->platform_id();
    auto hen = platform_.hen->info();
    const std::string provider_id = hen ? hen.value().id : "unknown";

    auto nova_owned = [&](const std::string& id, std::optional<P::Scope> scope) {
        P::Capability c;
        c.id = id;
        c.supported = c.available = true;
        c.permission_required = scope;
        c.provider = "nova";
        c.platforms = {platform_id};
        return c;
    };
    auto from_provider = [&](const std::string& id, std::optional<P::Scope> scope, const ProviderSupport& s) {
        P::Capability c = nova_owned(id, scope);
        c.supported = s.supported;
        c.available = s.supported && s.available;
        c.provider = provider_id;
        c.limitations = s.limitations;
        return c;
    };

    std::vector<P::Capability> caps;
    std::vector<std::string> seen;
    for (const auto& m : P::all_methods()) {
        const std::string id(m.capability);
        if (id.empty() || std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
        seen.push_back(id);
        if (id == "games.active" || id == "games.library") {
            caps.push_back(from_provider(id, m.scope, platform_.games->support()));
        } else if (id == "plugins.read" || id == "plugins.manage") {
            caps.push_back(from_provider(id, m.scope, platform_.plugins->support()));
        } else if (id == "telemetry.metrics") {
            // NOVA's own metrics are always measured; provider metrics are optional.
            P::Capability c = nova_owned(id, m.scope);
            auto s = platform_.telemetry->support();
            if (!s.supported) c.limitations.push_back("provider metrics unsupported; NOVA metrics only");
            else if (!s.available) c.limitations.push_back("provider metrics currently unavailable");
            for (auto& l : s.limitations) c.limitations.push_back(l);
            caps.push_back(c);
        } else if (id == "files.read" || id == "klog.read" || id == "console.notify" || id == "discovery.probe" || id == "storage.space" ||
                   id == "remoteplay.users" || id == "remoteplay.register") {
            P::Capability c = from_provider(id, m.scope, ProviderSupport{});  // unsupported unless live
            apply_live(c);
            caps.push_back(c);
        } else {
            caps.push_back(nova_owned(id, m.scope));
        }
    }
    const auto platform_events = platform_.events->supported_events();
    for (auto name : P::all_event_names()) {
        const std::string id = "events." + std::string(name);
        bool nova_ev = std::find_if(std::begin(kNovaEvents), std::end(kNovaEvents),
                                    [&](const char* n) { return name == n; }) != std::end(kNovaEvents);
        bool plat_ev = std::find(platform_events.begin(), platform_events.end(), std::string(name)) != platform_events.end();
        if (name == "files.roots_changed") {  // published by the files service (draft 1.2)
            auto files = live_.find("files.read");
            plat_ev = files != live_.end() && files->second().supported;
        }
        P::Capability c = nova_owned(id, P::Scope::ReadSystem);
        c.supported = c.available = nova_ev || plat_ev;
        c.provider = nova_ev ? "nova" : provider_id;
        if (name == "files.roots_changed") c.version = "1.2";
        caps.push_back(c);
    }
    std::lock_guard<std::mutex> lk(mu_);
    caps_ = std::move(caps);
}

std::optional<P::Capability> CapabilityRegistry::find(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto c : caps_)
        if (c.id == id) {
            apply_live(c);
            return c;
        }
    return std::nullopt;
}

nlohmann::json CapabilityRegistry::manifest(P::ScopeSet granted) const {
    std::lock_guard<std::mutex> lk(mu_);
    nlohmann::json arr = nlohmann::json::array();
    for (auto c : caps_) {
        apply_live(c);
        c.granted = !c.permission_required || granted.has(*c.permission_required);
        arr.push_back(P::to_json(c));
    }
    return arr;
}

}  // namespace nova::hen::bridge
