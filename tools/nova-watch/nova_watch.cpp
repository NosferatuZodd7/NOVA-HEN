// SPDX-License-Identifier: GPL-3.0-or-later
// nova-watch: prints every event a NOVA Bridge publishes, one JSON line each on
// stdout, for docs/HARDWARE_TEST_PLAN.md. Host tool built on NOVA-SDK's client.
// Status goes to stderr; the device secret and the pairing code are never printed.
// Builds on Linux/macOS and, on its own (no runtime), on Windows.
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#else
#include <sys/stat.h>

#include "nova_hen/common/fs.hpp"
#endif

#include <nova/client.hpp>

using nlohmann::json;

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

int usage() {
    std::fputs("usage: nova-watch --host HOST [--port N] --store FILE [--pair]\n"
               "  --host HOST   address of the NOVA Bridge (it must listen on the LAN for a console)\n"
               "  --port N      Bridge port (default 7710)\n"
               "  --store FILE  device credential: written by --pair, read otherwise; owner-only\n"
               "                (on Windows encrypted for your account with DPAPI)\n"
               "  --pair        pair first; the 6-digit code is read from stdin\n"
               "Prints each event as one JSON line on stdout; Ctrl-C stops.\n",
               stderr);
    return 2;
}

int fail(const std::string& what) {
    std::fprintf(stderr, "nova-watch: %s\n", what.c_str());
    return 1;
}

// The credential store (PROTOCOL.md 4.5: secure storage). POSIX: a file readable by the owner only.
// Windows: the file holds the credential encrypted with DPAPI for the current Windows account, never
// the device secret in clear; another account or PC cannot decrypt it.
#if defined(_WIN32)
bool store_exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(path), ec);
}

bool save_credential(const std::string& path, const std::string& text) {
    DATA_BLOB in{static_cast<DWORD>(text.size()), reinterpret_cast<BYTE*>(const_cast<char*>(text.data()))};
    DATA_BLOB out{};
    if (!::CryptProtectData(&in, L"nova-watch", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    const auto wpath = std::filesystem::path(path);
    HANDLE f = ::CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = f != INVALID_HANDLE_VALUE;
    DWORD written = 0;
    if (ok) ok = ::WriteFile(f, out.pbData, out.cbData, &written, nullptr) && written == out.cbData;
    if (f != INVALID_HANDLE_VALUE) {
        ::CloseHandle(f);
        if (!ok) ::DeleteFileW(wpath.c_str());
    }
    ::LocalFree(out.pbData);
    return ok;
}

std::optional<std::string> load_credential(const std::string& path, std::string& err) {
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    std::string blob((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (!f.good() && !f.eof()) {
        err = "cannot read " + path;
        return std::nullopt;
    }
    DATA_BLOB in{static_cast<DWORD>(blob.size()), reinterpret_cast<BYTE*>(blob.data())};
    DATA_BLOB out{};
    if (blob.empty() || !::CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        err = path + " cannot be decrypted by this Windows account: not a nova-watch credential, or made elsewhere";
        return std::nullopt;
    }
    std::string text(reinterpret_cast<const char*>(out.pbData), out.cbData);
    ::SecureZeroMemory(out.pbData, out.cbData);
    ::LocalFree(out.pbData);
    return text;
}
#else
bool store_exists(const std::string& path) { return nova::hen::path_exists(path); }

bool save_credential(const std::string& path, const std::string& text) {
    return static_cast<bool>(nova::hen::write_file_atomic(path, text, /*private_mode=*/true));
}

std::optional<std::string> load_credential(const std::string& path, std::string& err) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        err = "cannot read " + path;
        return std::nullopt;
    }
    if (st.st_mode & 077) {
        err = path + " is readable by others: chmod 600 it";
        return std::nullopt;
    }
    auto text = nova::hen::read_file(path);
    if (!text) {
        err = "cannot read " + path;
        return std::nullopt;
    }
    return text.value();
}
#endif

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
        if (store_exists(store)) return fail(store + " already exists: remove it, or run without --pair");
        if (auto c = client.connect(opts); !c.ok()) return fail("cannot connect: " + c.error().message);
        auto ticket = client.pair_begin(opts.client_name, opts.client_kind).get();
        if (!ticket.ok()) return fail("pairing refused: " + ticket.error().message);
        std::fputs(ticket->code_shown_on == "screen" ? "Pairing code (shown on the TV): "
                                                     : "Pairing code (printed on the NOVA payload's output): ", stderr);
        std::string code;
        if (!std::getline(std::cin, code)) return fail("no pairing code on stdin");
        auto paired = client.pair_complete(*ticket, code).get();
        if (!paired.ok()) return fail("pairing failed: " + paired.error().message);
        const auto& cred = paired->credentials;
        json saved = {{"device_id", cred.device_id}, {"device_secret", cred.device_secret}};
        if (!save_credential(store, saved.dump())) return fail("cannot write " + store);
        auto login = client.login(cred).get();
        if (!login.ok()) return fail("login failed: " + login.error().message);
        std::fprintf(stderr, "nova-watch: paired as %s; credential saved to %s (%s)\n", cred.device_id.c_str(),
                     store.c_str(),
#if defined(_WIN32)
                     "encrypted for this Windows account"
#else
                     "owner-only"
#endif
        );
    } else {
        std::string err;
        auto text = load_credential(store, err);
        if (!text) return fail(err);
        json saved = json::parse(*text, nullptr, false);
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
