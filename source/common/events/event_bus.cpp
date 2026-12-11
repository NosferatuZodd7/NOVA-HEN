// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/event_bus.hpp"

#include <vector>

#include <nova/protocol/methods.hpp>

namespace nova::hen {

bool event_matches(const std::string& pattern, const std::string& name) {
    return nova::protocol::event_pattern_matches(pattern, name);
}

int EventBus::subscribe(std::string pattern, Handler h) {
    std::lock_guard<std::mutex> lk(mu_);
    subs_[next_id_] = {std::move(pattern), std::move(h)};
    return next_id_++;
}

void EventBus::unsubscribe(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    subs_.erase(id);
}

void EventBus::publish(const BusEvent& ev) {
    std::vector<Handler> targets;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& [id, s] : subs_)
            if (event_matches(s.first, ev.name)) targets.push_back(s.second);
    }
    for (auto& h : targets) h(ev);  // outside the lock so handlers may (un)subscribe
}

}  // namespace nova::hen
