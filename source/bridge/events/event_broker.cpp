// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/bridge/event_broker.hpp"

#include <nova/protocol/crypto.hpp>

namespace nova::hen::bridge {

EventBroker::EventBroker(const IClock& clock) : clock_(clock), instance_(nova::protocol::random_hex(4)) {}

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
