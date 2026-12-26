// SPDX-License-Identifier: GPL-3.0-or-later
// nova-bridge-host: runs the real NOVA Bridge on Linux with the SIMULATED host
// platform. For development and for contract tests of other repositories.
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

#include "nova_hen/platform/host_platform.hpp"
#include "nova_hen/runtime.hpp"

namespace {
std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }

void usage() {
    std::puts(
        "usage: nova-bridge-host [--port N] [--data-dir DIR] [--lan] [--fixtures FILE]\n"
        "                        [--approve-elevated] [--session-ttl-ms N] [--files-dir DIR]\n"
        "                        [--klog-port N] [--notify] [--screen-approval]\n"
        "                        [--disk-space] [--remote-play] [--output-closed]\n"
        "                        [--verbose]\n"
        "  --port N            TCP port (default from config, 7710; 0 = ephemeral)\n"
        "  --data-dir DIR      NOVA data directory (default ./nova-data)\n"
        "  --lan               listen on the LAN address from config instead of 127.0.0.1\n"
        "                      (no TLS in protocol v1: only on a trusted network)\n"
        "  --fixtures FILE     host platform fixture (JSON); default: built-in minimal fixture\n"
        "  --approve-elevated  simulate console approval of the privileged scopes\n"
        "                      during pairing (development only; default: deny)\n"
        "  --files-dir DIR     simulated files tree for the fixture's ${FILES_DIR} (draft 1.2;\n"
        "                      default: DATA_DIR-sim-files)\n"
        "  --klog-port N       port of a klog service on 127.0.0.1 to relay (draft 1.2; host\n"
        "                      tests only, READ_KERNEL_LOG needs --approve-elevated)\n"
        "  --notify            draft 1.2 console.notify on (features.notify); notices are\n"
        "                      printed as SIMULATED SCREEN lines\n"
        "  --screen-approval   draft 1.2 approval by a code on the (simulated) screen only\n"
        "                      (features.screen_approval)\n"
        "  --disk-space        draft 1.2 storage.getSpace on (features.disk_space): the fixture's\n"
        "                      simulated disks\n"
        "  --remote-play       draft 1.2 remoteplay.* on (features.remote_play): the fixture's\n"
        "                      simulated users and PIN; PAIR_REMOTE_PLAY needs --approve-elevated\n"
        "                      or --screen-approval\n"
        "  --output-closed     as when the payload loader's connection is closed: pairing codes go\n"
        "                      to the (simulated) screen only\n"
        "  --session-ttl-ms N  session lifetime in ms (tests only, e.g. conformance session.expiry)\n"
        "  --verbose           echo logs to stderr\n"
        "The pairing code is printed to stdout. Everything platform-side is simulated.");
}
}  // namespace

int main(int argc, char** argv) {
    using namespace nova::hen;
    RuntimeOptions ro;
    ro.data_dir = "nova-data";
    host::HostOptions ho;
    bool approve = false, output_closed = false;
    long long session_ttl_ms = 0;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--port") {
            std::string v = next();
            char* end = nullptr;
            long p = std::strtol(v.c_str(), &end, 10);
            if (!end || *end || p < 0 || p > 65535) {
                std::fprintf(stderr, "invalid port %s\n", v.c_str());
                return 2;
            }
            ro.port = static_cast<int>(p);
        } else if (a == "--data-dir") {
            ro.data_dir = next();
        } else if (a == "--lan") {
            ro.lan_enabled = true;
        } else if (a == "--fixtures") {
            ho.fixture_path = next();
        } else if (a == "--files-dir") {
            ho.files_dir = std::filesystem::absolute(next()).string();
        } else if (a == "--klog-port") {
            const std::string v = next();
            char* end = nullptr;
            const long p = std::strtol(v.c_str(), &end, 10);
            if (v.empty() || *end || p < 0 || p > 65535) {
                std::fprintf(stderr, "invalid port %s\n", v.c_str());
                return 2;
            }
            ho.klog_port = static_cast<int>(p);
        } else if (a == "--approve-elevated") {
            approve = true;
        } else if (a == "--output-closed") {
            output_closed = true;
        } else if (a == "--notify" || a == "--screen-approval" || a == "--disk-space" || a == "--remote-play") {
            if (!ro.features) ro.features = Config::Features{};
            (a == "--notify" ? ro.features->notify : a == "--disk-space" ? ro.features->disk_space
             : a == "--remote-play" ? ro.features->remote_play : ro.features->screen_approval) = true;
        } else if (a == "--session-ttl-ms") {
            const std::string v = next();
            char* end = nullptr;
            session_ttl_ms = std::strtoll(v.c_str(), &end, 10);
            if (v.empty() || *end || session_ttl_ms < 1000 || session_ttl_ms > 86'400'000) {
                std::fprintf(stderr, "invalid session lifetime %s (1000..86400000 ms)\n", v.c_str());
                return 2;
            }
        } else if (a == "--verbose") {
            ro.echo_logs = true;
        } else if (a == "--help" || a == "-h") {
            usage();
            return 0;
        } else {
            std::fprintf(stderr, "unknown argument %s\n", a.c_str());
            usage();
            return 2;
        }
    }
    ho.data_dir = std::filesystem::absolute(ro.data_dir).string();
    ho.on_pairing_code = [output_closed](const std::string& client, const std::string& code) {
        if (!output_closed) std::cout << "PAIRING CODE for '" << client << "': " << code << std::endl;
        return !output_closed;
    };
    ho.on_screen = [](const std::string& line) { std::cout << "SIMULATED SCREEN: " << line << std::endl; };
    if (approve)
        ho.approve_elevated = [](const std::string& client, const std::vector<std::string>&) {
            std::cout << "SIMULATED console approval of elevated scopes for '" << client << "'" << std::endl;
            return true;
        };

    auto platform = host::make_host_platform(ho);
    if (!platform) {
        std::fprintf(stderr, "host platform: %s\n", platform.message().c_str());
        return 1;
    }
    auto rt = Runtime::create(std::move(platform.value()), ro);
    if (!rt) {
        std::fprintf(stderr, "runtime: %s\n", rt.message().c_str());
        return 1;
    }
    if (session_ttl_ms) rt.value()->bridge().auth().set_session_ttl_ms(session_ttl_ms);
    Status s = rt.value()->start_server();
    if (!s) {
        std::fprintf(stderr, "bridge: %s\n", s.message().c_str());
        return 1;
    }
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif
    std::cout << "NOVA Runtime (host, SIMULATED platform): Bridge listening on port " << rt.value()->port() << " path /nova/v1"
              << std::endl;
    while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::cout << "shutting down" << std::endl;
    rt.value()->stop();
    return 0;
}
