// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/profiles.hpp"

#include <algorithm>
#include <cctype>

#include "nova_hen/common/bounds.hpp"
#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

namespace {
// The only keys a profile may set. Bridge, security and plugin-quarantine
// settings are deliberately absent: a profile must never widen exposure.
const json kAllowed = {{"logging", {"level"}}, {"plugins", {"autoload"}}, {"telemetry", {"poll_interval_ms"}}};

bool valid_id(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (char c : id)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) return false;
    return true;
}
}  // namespace

ProfileManager::ProfileManager(ConfigStore& store, std::string profiles_dir, ApplyHook hook)
    : store_(store), dir_(std::move(profiles_dir)), hook_(std::move(hook)) {}

bool ProfileManager::settings_allowed(const json& settings, std::string* why) {
    if (!settings.is_object()) {
        if (why) *why = "settings must be an object";
        return false;
    }
    for (auto s = settings.begin(); s != settings.end(); ++s) {
        bool ok = kAllowed.contains(s.key()) && s.value().is_object();
        if (ok)
            for (auto k = s.value().begin(); k != s.value().end(); ++k) {
                const json& keys = kAllowed[s.key()];
                if (std::find(keys.begin(), keys.end(), k.key()) == keys.end()) {
                    ok = false;
                    if (why) *why = "profiles may not set " + s.key() + "." + k.key();
                    return false;
                }
            }
        if (!ok) {
            if (why) *why = "profiles may not set section " + s.key();
            return false;
        }
    }
    return true;
}

Status ProfileManager::load() {
    std::vector<Profile> loaded{{"default", "Default", "NOVA defaults for profile-managed keys",
                                 {{"logging", {{"level", "info"}}},
                                  {"plugins", {{"autoload", true}}},
                                  {"telemetry", {{"poll_interval_ms", 1000}}}}}};
    (void)make_dirs(dir_);
    auto names = list_dir(dir_);
    if (names) std::sort(names.value().begin(), names.value().end());  // which profiles fit the bound must not vary
    for (const auto& name : names ? names.value() : std::vector<std::string>{}) {
        if (loaded.size() == kMaxProfiles) break;  // Appendix B: at most 32 profiles
        if (name.size() < 6 || name.compare(name.size() - 5, 5, ".json") != 0 || name.front() == '.') continue;
        auto text = read_file(dir_ + "/" + name);
        if (!text) continue;
        json j = json::parse(text.value(), nullptr, false);
        if (j.is_discarded() || !j.is_object()) continue;
        Profile p{j.value("id", std::string()), j.value("name", std::string()), j.value("description", std::string()),
                  j.value("settings", json::object())};
        if (!valid_id(p.id) || p.id == "default" || !settings_allowed(p.settings, nullptr)) continue;
        if (!fits_list_item({{"id", p.id}, {"name", p.name}, {"description", p.description}, {"settings", p.settings}, {"active", false}}))
            continue;  // Appendix B: an item is at most 2 KiB
        loaded.push_back(std::move(p));
    }
    std::string active = "default";
    if (auto a = read_file(dir_ + "/.active")) active = a.value();
    std::lock_guard<std::mutex> lk(mu_);
    profiles_ = std::move(loaded);
    active_ = active;
    return ok_status();
}

std::vector<Profile> ProfileManager::list() const {
    std::lock_guard<std::mutex> lk(mu_);
    return profiles_;
}

Outcome<Profile> ProfileManager::get(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& p : profiles_)
        if (p.id == id) return Outcome<Profile>::ok(p);
    return Outcome<Profile>::unavailable("no profile " + id);
}

std::string ProfileManager::active() const {
    std::lock_guard<std::mutex> lk(mu_);
    return active_;
}

Status ProfileManager::apply(const std::string& id) {
    auto prof = get(id);
    if (!prof) return Status::from(prof);
    std::string why;
    if (!settings_allowed(prof.value().settings, &why)) return Status::denied(why);

    // 1. snapshot
    const Config before = store_.get();
    const std::string snapshot_path = dir_ + "/.snapshot.json";
    Status s = write_file_atomic(snapshot_path, config_to_json(before).dump(2));
    if (!s) return s;

    // 2. compute and validate the new config strictly
    json merged = config_to_json(before);
    merged.merge_patch(prof.value().settings);
    auto next = parse_config_strict(merged);
    if (!next) return Status::backend_error("profile produces invalid config: " + next.message());

    // 3. write + make live; 4. restore snapshot on any failure
    s = store_.save(next.value());
    if (s) s = hook_ ? hook_(next.value()) : ok_status();
    if (!s) {
        Status restored = store_.save(before);
        if (hook_) (void)hook_(before);
        return Status::backend_error("profile apply failed (" + s.message() + "); " +
                                     (restored ? "previous config restored" : "RESTORE FAILED: " + restored.message()));
    }
    (void)write_file_atomic(dir_ + "/.active", id);
    std::lock_guard<std::mutex> lk(mu_);
    active_ = id;
    return ok_status();
}

}  // namespace nova::hen
