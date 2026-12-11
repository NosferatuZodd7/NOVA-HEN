// SPDX-License-Identifier: GPL-3.0-or-later
// Game context: active title and library (read-only), and forwarding of
// platform events onto the NOVA event bus.
#pragma once

#include <nlohmann/json.hpp>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class GameContextService {
public:
    GameContextService(IGameContextProvider& games, IEventSource& events, EventBus& bus);
    Outcome<nlohmann::json> active() const;  // game object or null
    // {items, next_cursor?}; cursor is an offset encoded as a string.
    Outcome<nlohmann::json> library(const std::string& cursor, std::size_t limit) const;
    static nlohmann::json to_json(const GameInfo& g);

private:
    IGameContextProvider& games_;
};

}  // namespace nova::hen
