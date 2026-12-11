// SPDX-License-Identifier: GPL-3.0-or-later
// nova-watch: prints every event a NOVA Bridge publishes, one JSON line each on
// stdout, for docs/HARDWARE_TEST_PLAN.md. Host tool built on NOVA-SDK's client.
// Status goes to stderr; the device secret and the pairing code are never printed.
#include <sys/stat.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#include <nova/client.hpp>

#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

int usage() {
    std::fputs("usage: nova-watch --host HOST [--port N] --store FILE [--pair]\n"
               "  --host HOST   address of the NOVA Bridge (it must listen on the LAN for a console)\n"
               "  --port N      Bridge port (default 7710)\n"
               "  --store FILE  device credential: written owner-only by --pair, read otherwise\n"
               "  --pair        pair first; the 6-digit code is read from stdin\n"
               "Prints each event as one JSON line on stdout; Ctrl-C stops.\n",
               stderr);
    return 2;
}

int fail(const std::string& what) {
    std::fprintf(stderr, "nova-watch: %s\n", what.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    std::string host, store;
    int port = 7710;
    bool pair = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--host" && has_value) host = argv[++i];
        else if (a == "--port" && has_value) port = std::atoi(argv[++i]);
        else if (a == "--store" && has_value) store = argv[++i];
        else if (a == "--pair") pair = true;
        else return usage();
    }
    if (host.empty() || store.empty() || port < 1 || port > 65535) return usage();

    nova::ConnectionOptions opts;
    opts.endpoint.host = host;
    opts.endpoint.port = static_cast<std::uint16_t>(port);
    opts.client_name = "nova-watch";
    opts.client_kind = nova::ClientKind::Desktop;
    nova::Client client;

    if (pair) {
        // Overwriting would lose a pairing that stays registered on the console.
        if (nova::hen::path_exists(store)) return fail(store + " already exists: remove it, or run without --pair");
        if (auto c = client.connect(opts); !c.ok()) return fail("cannot connect: " + c.error().message);
        auto ticket = client.pair_begin(opts.client_name, opts.client_kind).get();
        if (!ticket.ok()) return fail("pairing refused: " + ticket.error().message);
        std::fputs("Pairing code (printed on the NOVA payload's output): ", stderr);
        std::string code;
        if (!std::getline(std::cin, code)) return fail("no pairing code on stdin");
        auto paired = client.pair_complete(*ticket, code).get();
        if (!paired.ok()) return fail("pairing failed: " + paired.error().message);
        const auto& cred = paired->credentials;
        json saved = {{"device_id", cred.device_id}, {"device_secret", cred.device_secret}};
        if (!nova::hen::write_file_atomic(store, saved.dump(), /*private_mode=*/true))
            return fail("cannot write " + store);
        auto login = client.login(cred).get();
        if (!login.ok()) return fail("login failed: " + login.error().message);
        std::fprintf(stderr, "nova-watch: paired as %s; credential saved to %s (owner-only)\n", cred.device_id.c_str(),
                     store.c_str());
    } else {
        struct stat st {};
        if (::stat(store.c_str(), &st) != 0) return fail("cannot read " + store);
        if (st.st_mode & 077) return fail(store + " is readable by others: chmod 600 it");
        auto text = nova::hen::read_file(store);
        json saved = text ? json::parse(text.value(), nullptr, false) : json();
        if (!saved.is_object() || !saved.value("device_id", json()).is_string() ||
            !saved.value("device_secret", json()).is_string())
            return fail(store + " is not a nova-watch credential");
        opts.credentials = nova::DeviceCredentials{saved["device_id"].get<std::string>(), saved["device_secret"].get<std::string>()};
        if (auto c = client.connect(opts); !c.ok()) return fail("cannot connect or log in: " + c.error().message);
    }

    auto sub = client.subscribe({"*"}, [](const nova::EventMessage& e) {
        json line = {{"event", e.name}, {"event_id", e.event_id}, {"ts", e.ts}, {"seq", e.seq},
                     {"source", e.source}, {"payload", e.payload}};
        if (e.correlation_id) line["correlation_id"] = *e.correlation_id;
        std::printf("%s\n", line.dump(-1, ' ', false, json::error_handler_t::replace).c_str());
        std::fflush(stdout);
    }).get();
    if (!sub.ok()) return fail("events.subscribe failed: " + sub.error().message);
    // Reconnects (for example across rest mode) log in again and restore the subscription.
    client.on_state_change([](nova::ConnectionState s) { std::fprintf(stderr, "nova-watch: %s\n", nova::to_string(s)); });

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::fputs("nova-watch: watching all events; Ctrl-C stops\n", stderr);
    while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    client.disconnect();
    return 0;
}
