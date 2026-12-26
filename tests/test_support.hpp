// SPDX-License-Identifier: GPL-3.0-or-later
// Shared test fixtures: temp data dir, manual clock, host runtime, and an
// in-process connection driven by a tiny protocol client built on nova-sdk.
#pragma once

#include <stdlib.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nova/protocol/auth.hpp>
#include <nova/protocol/envelope.hpp>

#include "nova_hen/platform/host_platform.hpp"
#include "nova_hen/runtime.hpp"

namespace nht {

using nlohmann::json;

struct TempDir {
    std::string path;
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "nova-hen-test-XXXXXX").string();
        path = mkdtemp(tmpl.data()) ? tmpl : "";
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

inline int threads_now() {
    int n = 0;
    for ([[maybe_unused]] const auto& e : std::filesystem::directory_iterator("/proc/self/task")) ++n;
    return n;
}

// A read that has answered may still be ending its thread.
inline bool threads_settle_at(int n) {
    for (int i = 0; i < 200 && threads_now() != n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return threads_now() == n;
}

inline std::string fixture_path() { return std::string(NOVA_HEN_SOURCE_DIR) + "/fixtures/host/default.json"; }

struct InProcConn : nova::hen::bridge::IConnection {
    std::string remote = "192.0.2.10";
    mutable std::mutex mu;
    std::vector<std::string> sent;
    bool closed = false;
    std::uint16_t close_code = 0;
    std::string close_reason;
    void send_text(const std::string& t) override {
        std::lock_guard<std::mutex> lk(mu);
        if (!closed) sent.push_back(t);
    }
    void close(std::uint16_t code, const std::string& reason) override {
        std::lock_guard<std::mutex> lk(mu);
        if (!closed) close_code = code, close_reason = reason;
        closed = true;
    }
    std::string remote_address() const override { return remote; }
    std::vector<json> messages() const {
        std::lock_guard<std::mutex> lk(mu);
        std::vector<json> out;
        for (auto& s : sent) out.push_back(json::parse(s));
        return out;
    }
};

struct Env {
    TempDir dir;
    TempDir files;  // the simulated files tree (draft 1.2), outside NOVA's data dir
    nova::hen::ManualClock clock;
    std::string last_code;            // the last code given to the output, also when it did not take it
    bool output_open = true;          // false: as when the payload loader's connection is closed
    std::string last_pair_client;
    std::vector<std::function<bool()>> toasts;  // one entry per on-screen toast requested; each is its still_pending
    std::vector<std::function<void(const std::string&)>> toast_reports;  // and its outcome callback
    bool approve = false;
    std::vector<std::string> screen;  // draft 1.2: lines shown on the simulated console screen
    std::function<int(const std::string&)> notice_call;  // the simulated console call of a notice, when set
    std::string last_screen_code;     // the code of the last "... PAIRING CODE <6 digits>" screen line
    std::unique_ptr<nova::hen::Runtime> rt;

    explicit Env(std::string fixture = fixture_path(), int klog_port = -1,
                 std::optional<nova::hen::Config::Features> features = std::nullopt,
                 std::shared_ptr<nova::hen::IDisksProvider> disks = nullptr,  // null: the fixture's
                 std::function<int(const std::string&)> code_call = nullptr,  // null: `screen` takes a code at once
                 std::shared_ptr<nova::hen::IRemotePlayProvider> remote_play = nullptr) {  // null: the fixture's
        using namespace nova::hen;
        host::HostOptions ho;
        ho.fixture_path = std::move(fixture);
        ho.data_dir = dir.path;
        ho.files_dir = files.path + "/sim";
        ho.klog_port = klog_port;
        ho.on_pairing_code = [this](const std::string& c, const std::string& code) {
            last_pair_client = c;
            last_code = code;
            return output_open;
        };
        ho.on_pairing_toast = [this](const std::string&, const std::string&, std::function<bool()> still_pending,
                                     std::function<void(const std::string&)> report) {
            toasts.push_back(std::move(still_pending));
            toast_reports.push_back(std::move(report));
        };
        ho.approve_elevated = [this](const std::string&, const std::vector<std::string>&) { return approve; };
        ho.on_screen = [this](const std::string& line) {
            screen.push_back(line);
            if (line.size() > 6 && line.find("PAIRING CODE ") == line.size() - 19) last_screen_code = line.substr(line.size() - 6);
        };
        ho.notice_call = [this](const std::string& text) { return notice_call ? notice_call(text) : (screen.push_back(text), 0); };
        ho.code_call = std::move(code_call);
        auto p = host::make_host_platform(ho);
        if (disks) p.value().disks = std::move(disks);
        if (remote_play) p.value().remote_play = std::move(remote_play);
        RuntimeOptions ro;
        ro.features = features;
        ro.data_dir = dir.path;
        ro.clock = &clock;
        auto r = Runtime::create(std::move(p.value()), ro);
        if (r) rt = std::move(r.value());
    }
    nova::hen::bridge::Bridge& bridge() { return rt->bridge(); }
};

struct Credentials {
    std::string device_id, secret;
};

class TestClient {
public:
    TestClient(nova::hen::bridge::Bridge& b, std::string remote = "192.0.2.10") : b_(b) {
        conn = std::make_shared<InProcConn>();
        conn->remote = std::move(remote);
        id = b_.open(conn);
        auto hello = conn->messages().at(0);
        server_nonce = hello["payload"]["server_nonce"];
    }
    ~TestClient() { b_.on_close(id); }

    // Sends raw text and returns the response for `rid` (or null).
    json send_raw(const std::string& text, const std::string& rid) {
        b_.on_text(id, text);
        for (auto& m : conn->messages())
            if (m.contains("status") && (rid.empty() ? m["id"].is_null() : m["id"] == rid)) last = m;
        return last;
    }
    json call(const std::string& method, json params = json::object(), std::optional<std::uint32_t> deadline = {},
              std::optional<std::string> idem = {}) {
        nova::protocol::Request r;
        r.id = "r-" + std::to_string(++n_);
        r.method = method;
        r.params = std::move(params);
        r.deadline_ms = deadline;
        r.idempotency_key = idem;
        std::string text = logged_in ? nova::protocol::sign_request(r, ++seq, key) : nova::protocol::encode(r);
        return send_raw(text, r.id);
    }
    // The same for a method whose answer may come from a later tick (RpcContext::later).
    json call_and_wait(const std::string& method, json params) {
        json r = call(method, std::move(params));
        const std::string rid = "r-" + std::to_string(n_);
        for (int i = 0; i < 500 && (!r.is_object() || r["id"] != rid); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            b_.tick(id);
            r = response(rid);
        }
        return r;
    }
    json response(const std::string& rid) const {
        for (auto& m : conn->messages())
            if (m.contains("status") && m["id"] == rid) return m;
        return {};
    }
    static std::string code_of(const json& resp) { return resp.value("status", "") == "error" ? resp["error"]["code"].get<std::string>() : "OK"; }

    // Pairs using the code the host notifier captured in `env`.
    std::optional<Credentials> pair(Env& env, const std::string& kind, std::vector<std::string> scopes = {}, const std::string& name = "test-client") {
        const std::string nonce = nova::protocol::generate_nonce();
        json b = call("auth.pair.begin", {{"client_name", name}, {"client_kind", kind},
                                          {"requested_scopes", scopes}, {"client_nonce", nonce}});
        if (code_of(b) != "OK") return std::nullopt;
        std::string pid = b["result"]["pairing_id"];
        const std::string& code = b["result"].value("code_shown_on", "") == "screen" ? env.last_screen_code : env.last_code;
        json c = call("auth.pair.complete", {{"pairing_id", pid}, {"proof", nova::protocol::pairing_proof(code, pid, nonce)}});
        if (code_of(c) != "OK") return std::nullopt;
        granted = c["result"]["granted_scopes"];
        return Credentials{c["result"]["device_id"], c["result"]["device_secret"]};
    }
    json login(const Credentials& cr, bool corrupt_proof = false) {
        const std::string nonce = nova::protocol::generate_nonce();
        std::string proof = *nova::protocol::login_proof(cr.secret, server_nonce, nonce);
        if (corrupt_proof) proof[0] = proof[0] == 'a' ? 'b' : 'a';
        json r = call("auth.login", {{"device_id", cr.device_id}, {"client_nonce", nonce}, {"proof", proof}});
        if (code_of(r) == "OK") {
            key = *nova::protocol::derive_session_key(cr.secret, server_nonce, nonce);
            logged_in = true;
        }
        return r;
    }
    std::vector<json> events(const std::string& name) const {
        std::vector<json> out;
        for (auto& m : conn->messages())
            if (m.value("type", "") == "event" && m["event"] == name) out.push_back(m);
        return out;
    }

    std::shared_ptr<InProcConn> conn;
    std::uint64_t id = 0;
    std::string server_nonce;
    nova::protocol::Digest256 key{};
    std::uint64_t seq = 0;
    bool logged_in = false;
    json granted;
    json last;

private:
    nova::hen::bridge::Bridge& b_;
    int n_ = 0;
};

}  // namespace nht
