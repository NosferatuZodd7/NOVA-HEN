// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/plugin_manager.hpp"

#include "nova_hen/common/bounds.hpp"
#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

PluginManager::PluginManager(IPluginProvider& provider, EventBus& bus, std::string state_path, int quarantine_after)
    : provider_(provider), bus_(bus), state_path_(std::move(state_path)), quarantine_after_(quarantine_after) {
    auto text = read_file(state_path_);
    if (!text) return;
    json j = json::parse(text.value(), nullptr, false);
    if (!j.is_object()) return;
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (!it.value().is_object()) continue;
        PluginRecord r;
        r.descriptor.id = it.key();
        r.enabled = it.value().value("enabled", true);
        r.quarantined = it.value().value("quarantined", false);
        r.consecutive_failures = it.value().value("consecutive_failures", 0);
        r.last_error = it.value().value("last_error", std::string());
        plugins_[it.key()] = r;
    }
}

void PluginManager::set_quarantine_threshold(int n) {
    std::lock_guard<std::mutex> lk(mu_);
    quarantine_after_ = n;
}

void PluginManager::persist_locked() {
    json j = json::object();
    for (auto& [id, r] : plugins_)
        j[id] = {{"enabled", r.enabled},
                 {"quarantined", r.quarantined},
                 {"consecutive_failures", r.consecutive_failures},
                 {"last_error", r.last_error}};
    (void)write_file_atomic(state_path_, j.dump(2));
}

Status PluginManager::refresh(bool autoload) {
    auto found = provider_.discover();
    if (!found) return Status::from(found);
    std::vector<BusEvent> events;
    {
        std::lock_guard<std::mutex> lk(mu_);
        std::size_t listed = 0;
        for (const auto& d : found.value()) {
            // Appendix B: plugins.list holds at most kMaxPlugins items of at most kMaxListItemBytes each.
            PluginRecord probe;
            probe.descriptor = d;
            probe.enabled = false;
            json item = to_json(probe);
            item["loaded"] = false;
            if (listed == kMaxPlugins || !fits_list_item(item)) continue;
            ++listed;
            PluginRecord& r = plugins_[d.id];
            r.descriptor = d;
            if (!autoload) {
                r.last_result = "skipped_autoload_off";
                continue;
            }
            if (!r.enabled) {
                r.last_result = "skipped_disabled";
                continue;
            }
            if (r.quarantined) {
                r.last_result = "skipped_quarantined";
                continue;
            }
            Status s = provider_.load(d.id);
            if (s) {
                r.consecutive_failures = 0;
                r.last_result = "loaded";
                r.last_error.clear();
                events.push_back({"plugin.loaded", {{"id", d.id}, {"version", d.version}}});
            } else {
                ++r.consecutive_failures;
                r.last_result = "failed";
                r.last_error = s.message();
                r.quarantined = r.consecutive_failures >= quarantine_after_;
                events.push_back({"plugin.failed",
                                  {{"id", d.id},
                                   {"error", s.message()},
                                   {"consecutive_failures", r.consecutive_failures},
                                   {"quarantined", r.quarantined}}});
            }
        }
        persist_locked();
    }
    for (auto& e : events) bus_.publish(e);
    return ok_status();
}

std::vector<PluginRecord> PluginManager::list() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<PluginRecord> out;
    for (auto& [id, r] : plugins_)
        if ((!r.descriptor.version.empty() || !r.descriptor.name.empty()) && out.size() < kMaxPlugins)
            out.push_back(r);  // discovered only; a plugin removed since an earlier refresh stays listed
    return out;
}

Outcome<PluginRecord> PluginManager::get(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = plugins_.find(id);
    if (it == plugins_.end() || it->second.descriptor.name.empty()) return Outcome<PluginRecord>::unavailable("no plugin " + id);
    return Outcome<PluginRecord>::ok(it->second);
}

Status PluginManager::set_enabled(const std::string& id, bool enabled) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = plugins_.find(id);
    if (it == plugins_.end() || it->second.descriptor.name.empty()) return Status::unavailable("no plugin " + id);
    it->second.enabled = enabled;
    if (enabled) {
        it->second.quarantined = false;
        it->second.consecutive_failures = 0;
    }
    persist_locked();
    return ok_status();
}

json PluginManager::to_json(const PluginRecord& r) {
    return {{"id", r.descriptor.id},
            {"name", r.descriptor.name},
            {"version", r.descriptor.version},
            {"api_version", r.descriptor.api_version},
            {"enabled", r.enabled},
            {"quarantined", r.quarantined}};
}

json PluginManager::health_json(const PluginRecord& r) {
    return {{"id", r.descriptor.id},
            {"status", r.quarantined ? "quarantined" : r.last_result == "failed" ? "failing" : "ok"},
            {"last_result", r.last_result},
            {"last_error", r.last_error},
            {"consecutive_failures", r.consecutive_failures},
            {"isolation", "none"}};
}

}  // namespace nova::hen
