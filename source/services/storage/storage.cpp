// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/storage.hpp"

#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

Outcome<std::string> StorageService::resolve(const std::string& root_id, const std::string& relative, bool for_write) const {
    if (!provider_.support().supported) return Outcome<std::string>::unsupported();
    if (!is_safe_relative_path(relative)) return Outcome<std::string>::denied("path rejected");
    for (const auto& r : provider_.roots()) {
        if (r.id != root_id) continue;
        if (for_write && !r.writable) return Outcome<std::string>::denied("root is read-only");
        std::string full = r.path + "/" + relative;
        if (!is_within(r.path, full)) return Outcome<std::string>::denied("path escapes root");
        return Outcome<std::string>::ok(full);
    }
    return Outcome<std::string>::denied("root not allow-listed");
}

Outcome<json> StorageService::describe() const {
    if (!provider_.support().supported) return Outcome<json>::unsupported();
    json arr = json::array();
    for (const auto& r : provider_.roots()) {
        auto free = provider_.free_bytes(r.id);
        arr.push_back({{"id", r.id}, {"writable", r.writable}, {"free_bytes", free ? json(free.value()) : json()}});
    }
    return Outcome<json>::ok({{"roots", arr}});
}

}  // namespace nova::hen
