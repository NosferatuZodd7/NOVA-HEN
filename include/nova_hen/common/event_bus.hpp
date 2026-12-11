// SPDX-License-Identifier: GPL-3.0-or-later
// In-process publish/subscribe used by services; the Bridge EventBroker is one subscriber.
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

namespace nova::hen {

struct BusEvent {
    BusEvent() = default;
    BusEvent(std::string n, nlohmann::json p = nlohmann::json::object(), std::string corr = {}, std::string src = "nova")
        : name(std::move(n)), payload(std::move(p)), correlation_id(std::move(corr)), source(std::move(src)) {}
    std::string name;
    nlohmann::json payload = nlohmann::json::object();
    std::string correlation_id;
    std::string source = "nova";
};

// Same pattern rules as the protocol (nova::protocol::event_pattern_matches).
bool event_matches(const std::string& pattern, const std::string& name);

class EventBus {
public:
    using Handler = std::function<void(const BusEvent&)>;
    int subscribe(std::string pattern, Handler h);
    void unsubscribe(int id);
    void publish(const BusEvent& ev);

private:
    std::mutex mu_;
    int next_id_ = 1;
    std::map<int, std::pair<std::string, Handler>> subs_;
};

}  // namespace nova::hen
