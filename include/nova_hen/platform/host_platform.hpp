// SPDX-License-Identifier: GPL-3.0-or-later
// SIMULATED host platform for Linux development and tests. Every answer comes
// from a JSON fixture file; nothing here talks to a console.
#pragma once

#include <functional>
#include <string>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen::host {

struct HostOptions {
    std::string fixture_path;  // JSON fixture file; empty = built-in minimal fixture
    std::string data_dir;      // substituted for "${DATA_DIR}" in storage roots
    // Where pairing codes go (stdout in nova-bridge-host, captured in tests).
    std::function<void(const std::string& client_name, const std::string& code)> on_pairing_code;
    // Simulated console approval for MANAGE_PLUGINS / ADMIN_OPERATIONS. Default: deny.
    std::function<bool(const std::string& client_name, const std::vector<std::string>& scopes)> approve_elevated;
};

Outcome<Platform> make_host_platform(const HostOptions& opts);

// Lets tests push a simulated platform event through the host IEventSource.
void host_emit_event(IEventSource& source, const PlatformEvent& ev);

}  // namespace nova::hen::host
