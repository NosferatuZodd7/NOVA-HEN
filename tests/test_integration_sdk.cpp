// SPDX-License-Identifier: GPL-3.0-or-later
// Contract test: the real nova-sdk C++ client against the real NOVA Bridge
// over loopback TCP: pairing -> login -> capabilities -> jobs -> events.
// Exits 77 (ctest SKIP) when nova-sdk did not provide nova::client.
#include <cstdio>

#ifndef NOVA_HEN_HAVE_SDK_CLIENT
int main() {
    std::puts("SKIP: nova-sdk nova::client target not available; integration test not built");
    return 77;
}
#else

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include <nova/client.hpp>

#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace std::chrono_literals;

TEST(sdk_client_pair_login_capabilities_jobs_events) {
    nht::Env env;
    env.approve = true;
    REQUIRE(env.rt != nullptr);
    nova::hen::bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());

    nova::Client client;
    nova::ConnectionOptions opts;
    opts.endpoint.port = server.port();
    opts.client_name = "integration-test";
    opts.client_kind = nova::ClientKind::Desktop;
    opts.reconnect.enabled = false;
    auto connected = client.connect(opts);
    REQUIRE(connected.ok());
    REQUIRE(client.hello().has_value());
    CHECK_EQ(client.hello()->provider, "host-sim");

    // Pre-login: reduced system.getInfo only.
    auto pre = client.system().get_info().get();
    REQUIRE(pre.ok());
    CHECK(!pre->firmware.has_value());

    auto ticket = client.pair_begin("integration-test", nova::ClientKind::Desktop,
                                    nova::ScopeSet{nova::protocol::Scope::ReadSystem, nova::protocol::Scope::ReadDiagnostics,
                                                   nova::protocol::Scope::ManageJobs, nova::protocol::Scope::ReadTelemetry})
                      .get();
    REQUIRE(ticket.ok());
    auto paired = client.pair_complete(*ticket, env.last_code).get();
    REQUIRE(paired.ok());
    CHECK(paired->granted_scopes.has(nova::protocol::Scope::ManageJobs));

    auto login = client.login(paired->credentials).get();
    REQUIRE(login.ok());
    CHECK(!login->capabilities.empty());

    auto caps = client.system().get_capabilities().get();
    REQUIRE(caps.ok());
    bool found_jobs = false;
    for (auto& c : *caps) found_jobs = found_jobs || (c.id == "jobs" && c.supported && c.granted);
    CHECK(found_jobs);
    auto info = client.system().get_info().get();
    REQUIRE(info.ok());
    CHECK_EQ(info->platform, "host");
    CHECK(info->provider.has_value());

    std::mutex mu;
    std::condition_variable cv;
    std::string completed_id;
    auto sub = client.subscribe({"job.*"}, [&](const nova::EventMessage& e) {
        if (e.name != "job.completed") return;
        std::lock_guard<std::mutex> lk(mu);
        completed_id = e.correlation_id.value_or("");
        cv.notify_all();
    }).get();
    REQUIRE(sub.ok());

    auto job = client.diagnostics().get_report().get();
    REQUIRE(job.ok());
    {
        std::unique_lock<std::mutex> lk(mu);
        cv.wait_for(lk, 5s, [&] { return !completed_id.empty(); });
    }
    CHECK_EQ(completed_id, job->job_id);
    auto fetched = client.jobs().get(job->job_id).get();
    REQUIRE(fetched.ok());
    CHECK(fetched->state == nova::protocol::JobState::Completed);
    auto jobs = client.jobs().list().get();
    CHECK(jobs.ok() && !jobs->empty());
    auto lib = client.games().get_library().get();  // READ_LIBRARY was not requested
    CHECK(!lib.ok() && lib.code() == nova::ErrorCode::PermissionDenied);
    auto health = client.system().get_health().get();
    CHECK(health.ok());
    auto metrics = client.telemetry().get_metrics().get();
    CHECK(metrics.ok() && metrics->size() >= 2);

    client.disconnect();
    server.stop();
}

// Draft 1.2 storage.getSpace (PROTOCOL.md §10.6), off (the default) and on. READ_TELEMETRY is a default scope, so
// credentials from before the feature work.
TEST(sdk_client_disk_space) {
    for (bool on : {false, true}) {
        nova::hen::Config::Features f;
        f.disk_space = on;
        nht::Env env(nht::fixture_path(), -1, f);
        REQUIRE(env.rt != nullptr);
        nova::hen::bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
        REQUIRE(server.start().is_ok());
        nova::Client client;
        nova::ConnectionOptions opts;
        opts.endpoint.port = server.port();
        opts.reconnect.enabled = false;
        REQUIRE(client.connect(opts).ok());
        auto ticket = client.pair_begin("disk-test", nova::ClientKind::Tv).get();  // the kind's default scopes
        REQUIRE(ticket.ok());
        auto paired = client.pair_complete(*ticket, env.last_code).get();
        REQUIRE(paired.ok());
        REQUIRE(client.login(paired->credentials).get().ok());
        auto cap = client.capability("storage.space");
        REQUIRE(cap.has_value());
        CHECK_EQ(cap->supported, on);
        auto in = client.storage().get_space("internal").get();
        if (!on) {
            CHECK(in.code() == nova::ErrorCode::CapabilityUnsupported);
        } else {
            REQUIRE(in.ok());
            CHECK(in->free_bytes == 30140817ull * 4096 && in->total_bytes == 241124590ull * 4096);
            auto usb7 = client.storage().get_space("usb7").get();
            CHECK(usb7.ok() && !usb7->available && !usb7->free_bytes);
            CHECK(client.storage().get_space("usb1").get().code() == nova::ErrorCode::CapabilityUnavailable);
        }
        CHECK(client.system().get_status().get().ok());
        client.disconnect();
        server.stop();
    }
}

// Draft 1.2 remoteplay.* (PROTOCOL.md §10.8), with the fixture's users and PIN; the PIN ends with its connection.
TEST(sdk_client_remote_play_registration) {
    nova::hen::Config::Features f;
    f.remote_play = true;
    nht::Env env(nht::fixture_path(), -1, f);
    env.approve = true;
    REQUIRE(env.rt != nullptr);
    nova::hen::bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
    REQUIRE(server.start().is_ok());
    nova::ConnectionOptions opts;
    opts.endpoint.port = server.port();
    opts.reconnect.enabled = false;
    std::vector<nova::DeviceCredentials> creds;
    for (const char* name : {"PC", "TV"}) {
        nova::Client client;
        REQUIRE(client.connect(opts).ok());
        auto ticket = client.pair_begin(name, nova::ClientKind::Desktop, nova::ScopeSet{nova::protocol::Scope::PairRemotePlay}).get();
        REQUIRE(ticket.ok());
        auto paired = client.pair_complete(*ticket, env.last_code).get();
        REQUIRE(paired.ok());
        creds.push_back(paired->credentials);
    }
    nova::Client pc, tv;
    REQUIRE(pc.connect(opts).ok() && pc.login(creds[0]).get().ok());
    REQUIRE(tv.connect(opts).ok() && tv.login(creds[1]).get().ok());
    auto users = pc.remoteplay().users().get();
    REQUIRE(users.ok() && users->size() == 2);
    CHECK(users->at(0).foreground && users->at(0).account_id == "AQIDBAUGBwg=" && users->at(1).no_account);
    auto pin = pc.remoteplay().register_begin().get();
    CHECK(pin.ok() && pin->pin == "01234567" && pin->expires_in_s == 120);
    CHECK(tv.remoteplay().register_begin().get().code() == nova::ErrorCode::Conflict);
    pc.disconnect();
    bool free = false;
    for (int i = 0; i < 40 && !free; ++i) {
        std::this_thread::sleep_for(50ms);
        free = tv.remoteplay().register_begin().get().ok();
    }
    CHECK(free);
    auto registered = tv.remoteplay().register_end().get();
    CHECK(registered.ok() && *registered == false);
    tv.disconnect();
    server.stop();
}

// Over TCP, on one connection: a drive that never answers delays no other disk, and the server stops with it hung.
TEST(sdk_client_disk_space_with_a_stuck_drive) {
    struct StuckUsb final : nova::hen::IDisksProvider {
        std::atomic<bool> released{false};
        mutable std::atomic<bool> returned{false};
        nova::hen::ProviderSupport support() const override { return {true, true, {}}; }
        int stat_place(const std::string& place, nova::hen::DiskStat& out) const override {
            const bool stuck = place == "/mnt/usb0";
            while (stuck && !released) std::this_thread::sleep_for(1ms);
            out = {place, 512, 100, 50};
            if (stuck) returned = true;
            return 0;
        }
    };
    auto disks = std::make_shared<StuckUsb>();
    {
        nova::hen::Config::Features f;
        f.disk_space = true;
        nht::Env env(nht::fixture_path(), -1, f, disks);
        REQUIRE(env.rt != nullptr);
        nova::hen::bridge::BridgeServer server(env.bridge(), env.rt->log(), {"127.0.0.1", 0, 8, 2000});
        REQUIRE(server.start().is_ok());
        nova::Client client;
        nova::ConnectionOptions opts;
        opts.endpoint.port = server.port();
        opts.reconnect.enabled = false;
        REQUIRE(client.connect(opts).ok());
        auto ticket = client.pair_begin("disk-test", nova::ClientKind::Desktop).get();
        REQUIRE(ticket.ok());
        auto paired = client.pair_complete(*ticket, env.last_code).get();
        REQUIRE(paired.ok());
        REQUIRE(client.login(paired->credentials).get().ok());
        const auto t0 = std::chrono::steady_clock::now();
        auto usb = client.storage().get_space("usb0");
        CHECK(client.storage().get_space("internal").get().ok());
        CHECK(client.system().get_status().get().ok());
        CHECK(std::chrono::steady_clock::now() - t0 < 1500ms);
        CHECK(usb.get().code() == nova::ErrorCode::CapabilityUnavailable);
        const auto took = std::chrono::steady_clock::now() - t0;
        CHECK(took >= 1900ms && took < 4s);
        auto unanswered = client.storage().get_space("usb0");
        const auto t1 = std::chrono::steady_clock::now();
        server.stop();
        CHECK(std::chrono::steady_clock::now() - t1 < 3s);
        CHECK(!unanswered.get().ok());
        client.disconnect();
    }
    CHECK(!disks->returned);
    disks->released = true;
    for (int i = 0; i < 500 && !disks->returned; ++i) std::this_thread::sleep_for(10ms);
    CHECK(disks->returned.load());
}

NHT_MAIN()
#endif
