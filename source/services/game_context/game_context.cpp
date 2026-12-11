// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/game_context.hpp"

#include "nova_hen/core/clock.hpp"

using nlohmann::json;

namespace nova::hen {

GameContextService::GameContextService(IGameContextProvider& games, IEventSource& events, EventBus& bus) : games_(games) {
    events.set_sink([&bus](const PlatformEvent& e) { bus.publish(BusEvent{e.name, e.payload, {}, "platform"}); });
}

json GameContextService::to_json(const GameInfo& g) {
    return {{"title_id", g.title_id},
            {"name", g.name},
            {"started_at", g.started_at_ms ? json(iso8601(g.started_at_ms)) : json()}};
}

Outcome<json> GameContextService::active() const {
    auto a = games_.active_game();
    if (!a) return Outcome<json>::from(a);
    return Outcome<json>::ok(a.value() ? to_json(*a.value()) : json());
}

Outcome<json> GameContextService::library(const std::string& cursor, std::size_t limit) const {
    auto lib = games_.library();
    if (!lib) return Outcome<json>::from(lib);
    std::size_t start = 0;
    if (!cursor.empty()) {
        try {
            start = static_cast<std::size_t>(std::stoul(cursor));
        } catch (...) {
            return Outcome<json>::fail(OutcomeCode::Unavailable, "bad cursor");
        }
    }
    const auto& items = lib.value();
    json arr = json::array();
    for (std::size_t i = start; i < items.size() && arr.size() < limit; ++i) arr.push_back(to_json(items[i]));
    json out = {{"items", arr}};
    if (start + limit < items.size()) out["next_cursor"] = std::to_string(start + limit);
    return Outcome<json>::ok(out);
}

}  // namespace nova::hen
