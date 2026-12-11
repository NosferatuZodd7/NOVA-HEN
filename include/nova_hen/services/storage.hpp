// SPDX-License-Identifier: GPL-3.0-or-later
// Storage access is limited to provider-declared roots; any path is resolved
// against a root id and rejected if it would leave that root.
#pragma once

#include <string>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class StorageService {
public:
    explicit StorageService(IStorageProvider& provider) : provider_(provider) {}
    Outcome<std::string> resolve(const std::string& root_id, const std::string& relative, bool for_write) const;
    Outcome<nlohmann::json> describe() const;  // roots + free space

private:
    IStorageProvider& provider_;
};

}  // namespace nova::hen
