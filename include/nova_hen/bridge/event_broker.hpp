// SPDX-License-Identifier: GPL-3.0-or-later
// Turns bus events into protocol events: monotonic seq per Bridge instance and
// a unique event_id. Delivery (who is subscribed) is decided by the Bridge.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include <nova/protocol/envelope.hpp>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/core/clock.hpp"

namespace nova::hen::bridge {

class EventBroker {
public:
    explicit EventBroker(const IClock& clock);
    nova::protocol::Event make(const BusEvent& ev);
    std::uint64_t last_seq() const { return seq_.load(); }

private:
    const IClock& clock_;
    std::atomic<std::uint64_t> seq_{0};
    std::string instance_;  // random per Bridge start, makes event_id unique across restarts
};

}  // namespace nova::hen::bridge
