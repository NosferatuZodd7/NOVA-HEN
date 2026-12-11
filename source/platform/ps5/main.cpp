// SPDX-License-Identifier: GPL-3.0-or-later
// nova-hen-ps5.elf (legacy name): the NOVA Runtime payload for a PS5 already in
// homebrew state, by any activator (it is not one). Data in /data/nova; binds 127.0.0.1 unless bridge.lan_enabled is
// set in /data/nova/config.json. Build verified only.
#include <csignal>
#include <cstdio>
#include <unistd.h>

#include "nova_hen/runtime.hpp"
#include "ps5_platform.hpp"

namespace {
volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }
}  // namespace

int main() {
    using namespace nova::hen;
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGINT, on_signal);
    RuntimeOptions ro;
    ro.data_dir = "/data/nova";
    ro.echo_logs = true;
    auto rt = Runtime::create(ps5::make_platform(ro.data_dir), ro);
    if (!rt) {
        std::fprintf(stderr, "NOVA: runtime failed: %s\n", rt.message().c_str());
        return 1;
    }
    Status s = rt.value()->start_server();
    if (!s) {
        std::fprintf(stderr, "NOVA: bridge failed: %s\n", s.message().c_str());
        return 1;
    }
    std::printf("NOVA Runtime (PS5): Bridge listening on port %u\n", static_cast<unsigned>(rt.value()->port()));
    std::fflush(stdout);
    while (!g_stop) sleep(1);
    rt.value()->stop();
    return 0;
}
