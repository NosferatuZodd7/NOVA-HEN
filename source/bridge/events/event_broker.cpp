// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/event_broker.hpp"

#include <cstdio>

#include <nova/protocol/crypto.hpp>

namespace nova::hen::bridge {

namespace {
// Tells event ids of different runs apart. Not a secret: the clock serves when the random source is down.
std::string instance_id(const IClock& clock) {
    try {
        return nova::protocol::random_hex(4);
    } catch (const std::exception&) {
        char b[9];
        std::snprintf(b, sizeof b, "%08llx", static_cast<unsigned long long>(clock.wall_ms() & 0xffffffffLL));
        return b;
    }
}
}  // namespace

EventBroker::EventBroker(const IClock& clock) : clock_(clock), instance_(instance_id(clock)) {}

nova::protocol::Event EventBroker::make(const BusEvent& ev) {
    nova::protocol::Event e;
    e.seq = ++seq_;
    e.event = ev.name;
    e.event_id = "e-" + instance_ + "-" + std::to_string(e.seq);
    e.ts = iso8601(clock_.wall_ms());
    e.source = ev.source;
    if (!ev.correlation_id.empty()) e.correlation_id = ev.correlation_id;
    e.payload = ev.payload.is_null() ? nlohmann::json::object() : ev.payload;
    return e;
}

}  // namespace nova::hen::bridge
