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
    // Draft 1.2: substituted for "${FILES_DIR}" in files roots; empty = data_dir + "-sim-files".
    std::string files_dir;
    int klog_port = -1;  // draft 1.2: overrides the fixture's klog port (tests, --klog-port); -1 = fixture
    // Where pairing codes go (stdout in nova-bridge-host, captured in tests); false: the output is closed.
    std::function<bool(const std::string& client_name, const std::string& code)> on_pairing_code;
    // Test double for the console's on-screen toast; `report` takes its outcome line. Default: none (no toast
    // on the host; the outcome is "not supported on this platform").
    std::function<void(const std::string& client_name, const std::string& code, std::function<bool()> still_pending,
                       std::function<void(const std::string& outcome)> report)>
        on_pairing_toast;
    // Draft 1.2: the simulated console screen for notices and codes on the screen only (one line each; a code
    // line ends in "PAIRING CODE <6 digits>"). Default: none (no screen).
    std::function<void(const std::string& line)> on_screen;
    // Simulated console call of a notice, instead of on_screen (its status; it may block). Runs on its own thread.
    std::function<int(const std::string& text)> notice_call;
    // The same for a code on the screen only.
    std::function<int(const std::string& text)> code_call;
    // Simulated console approval for MANAGE_PLUGINS / ADMIN_OPERATIONS. Default: deny.
    std::function<bool(const std::string& client_name, const std::vector<std::string>& scopes)> approve_elevated;
};

Outcome<Platform> make_host_platform(const HostOptions& opts);

// Lets tests push a simulated platform event through the host IEventSource.
void host_emit_event(IEventSource& source, const PlatformEvent& ev);

}  // namespace nova::hen::host
