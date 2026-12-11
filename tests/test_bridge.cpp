// SPDX-License-Identifier: GPL-3.0-or-later
// Bridge managers and methods over the in-process connection.
#include <set>
#include <thread>

#include "nova_hen/common/fs.hpp"

#include "nova_hen/bridge/rate_limiter.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using namespace nova::hen::bridge;
using nht::TestClient;
using nlohmann::json;
namespace P = nova::protocol;

TEST(token_bucket_20_per_second_burst_40) {
    TokenBucket b;
    std::int64_t t = 1000;
    int ok = 0;
    for (int i = 0; i < 50; ++i) ok += b.take(t) == 0;
    CHECK_EQ(ok, 40);
    CHECK(b.take(t) > 0);
    t += 500;  // +10 tokens
    ok = 0;
    for (int i = 0; i < 20; ++i) ok += b.take(t) == 0;
    CHECK_EQ(ok, 10);
}

TEST(failed_login_limiter_5_per_minute) {
    FailedLoginLimiter l;
    for (int i = 0; i < 5; ++i) {
        CHECK_EQ(l.blocked_for("192.0.2.1", 1000), 0);
        l.record_failure("192.0.2.1", 1000);
    }
    CHECK(l.blocked_for("192.0.2.1", 1000) > 0);
    CHECK_EQ(l.blocked_for("192.0.2.2", 1000), 0);
    CHECK_EQ(l.blocked_for("192.0.2.1", 61'000), 0);
}

TEST(permission_defaults_and_elevation) {
    auto tv = PermissionManager::grant(P::ClientKind::Tv, {}, false);
    CHECK(tv == P::default_scopes(P::ClientKind::Tv));
    CHECK(!tv.has(P::Scope::ManageJobs));
    P::ScopeSet want{P::Scope::ReadSystem, P::Scope::AdminOperations, P::Scope::ManagePlugins};
    auto denied = PermissionManager::grant(P::ClientKind::Desktop, want, false);
    CHECK(denied.has(P::Scope::ReadSystem));
    CHECK(!denied.has(P::Scope::AdminOperations));
    auto approved = PermissionManager::grant(P::ClientKind::Desktop, want, true);
    CHECK(approved.has(P::Scope::AdminOperations));
    CHECK(approved.has(P::Scope::ManagePlugins));
    CHECK(!approved.has(P::Scope::MediaStream));  // fewer than default if asked
    CHECK(PermissionManager::allowed(tv, "system.getInfo"));
    CHECK(!PermissionManager::allowed(tv, "jobs.cancel"));
}

TEST(hello_and_reduced_prelogin_info) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto hello = c.conn->messages().at(0);
    CHECK_EQ(hello["event"], "hello");
    CHECK(P::is_lower_hex(hello["payload"]["server_nonce"].get<std::string>(), 32));
    CHECK_EQ(hello["payload"]["provider"], "host-sim");
    auto info = c.call("system.getInfo");
    CHECK_EQ(TestClient::code_of(info), "OK");
    CHECK_EQ(info["result"]["platform"], "host");
    CHECK(!info["result"].contains("firmware"));
    CHECK(!info["result"].contains("provider"));
}

TEST(pair_login_and_core_methods) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop");
    REQUIRE(cred.has_value());
    CHECK_EQ(env.last_pair_client, "test-client");
    CHECK(c.granted.size() == P::default_scopes(P::ClientKind::Desktop).to_strings().size());
    auto login = c.login(*cred);
    REQUIRE(TestClient::code_of(login) == "OK");
    CHECK_EQ(login["result"]["session_expires_in_ms"], 3600000);
    CHECK(login["result"]["capabilities"].is_array());

    auto info = c.call("system.getInfo");
    CHECK_EQ(info["result"]["firmware"], "simulated-11.00");
    CHECK_EQ(info["result"]["provider"]["id"], "host-sim");
    CHECK_EQ(c.call("system.getStatus")["result"]["lan_enabled"], false);
    CHECK_EQ(c.call("system.getHealth")["result"]["status"], "degraded");  // sim.broken failed to load
    CHECK_EQ(c.call("games.getActive")["result"]["title_id"], "SIMU00001");
    auto lib = c.call("games.getLibrary", {{"limit", 2}});
    CHECK_EQ(lib["result"]["items"].size(), 2u);
    CHECK_EQ(c.call("games.getLibrary", {{"limit", 500}})["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.call("sessions.list")["result"]["sessions"].size(), 1u);
    CHECK_EQ(c.call("sessions.getActive")["result"]["device_id"], cred->device_id);
    CHECK_EQ(c.call("plugins.list")["result"]["plugins"].size(), 2u);
    CHECK_EQ(c.call("plugins.getInfo", {{"id", "sim.overlay"}})["result"]["loaded"], true);
    CHECK_EQ(c.call("plugins.getHealth", {{"id", "sim.broken"}})["result"]["plugin"]["last_result"], "failed");
    CHECK_EQ(c.call("plugins.getInfo", {{"id", "x"}})["error"]["code"], "NOT_FOUND");
    auto metrics = c.call("telemetry.getMetrics")["result"]["metrics"];
    CHECK(metrics.size() == 4);
    CHECK_EQ(c.call("profiles.list")["result"]["active"], "default");
    CHECK_EQ(c.call("profiles.apply", {{"id", "default"}})["result"]["active"], "default");
    CHECK_EQ(c.call("profiles.get", {{"id", "nope"}})["error"]["code"], "NOT_FOUND");
    CHECK(c.call("diagnostics.getLogs", {{"limit", 5}})["result"]["items"].size() <= 5);
    CHECK_EQ(c.call("diagnostics.getLogs", {{"level", "loud"}})["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.call("notifications.list")["result"]["notifications"].size(), 0u);
    CHECK_EQ(c.call("no.such.method")["error"]["code"], "METHOD_NOT_FOUND");
}

TEST(capabilities_come_from_provider_declarations) {
    nht::TempDir d;
    const std::string f = d.path + "/fx.json";
    REQUIRE(write_file_atomic(f, R"({"fixture_version":1,"hen":{"id":"sim2"},
        "games":{"supported":true,"available":false},"plugins":{"supported":false},
        "telemetry":{"supported":false},"events":["game.started"]})").is_ok());
    nht::Env env(f);
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(cred.has_value());
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    auto caps = c.call("system.getCapabilities")["result"]["capabilities"];
    auto find = [&](const std::string& id) {
        for (auto& x : caps)
            if (x["id"] == id) return x;
        return json();
    };
    CHECK_EQ(find("games.active")["supported"], true);
    CHECK_EQ(find("games.active")["available"], false);
    CHECK_EQ(find("games.active")["provider"], "sim2");
    CHECK_EQ(find("plugins.read")["supported"], false);
    CHECK_EQ(find("jobs")["granted"], true);
    CHECK_EQ(find("auth.devices")["granted"], false);
    CHECK_EQ(find("events.game.started")["supported"], true);
    CHECK_EQ(find("events.game.exited")["supported"], false);
    CHECK(!find("telemetry.metrics")["limitations"].empty());
    CHECK_EQ(c.call("games.getActive")["error"]["code"], "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(c.call("plugins.list")["error"]["code"], "CAPABILITY_UNSUPPORTED");
    CHECK_EQ(c.call("telemetry.getMetrics")["result"]["metrics"].size(), 3u);  // NOVA metrics + provider status
}

TEST(jobs_and_events_flow) {
    nht::Env env;
    env.approve = true;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "READ_DIAGNOSTICS", "MANAGE_JOBS", "MANAGE_PLUGINS"});
    REQUIRE(cred.has_value());
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK_EQ(c.call("events.subscribe", {{"events", {"job.*", "plugin.*"}}})["result"]["subscribed"].size(), 2u);
    CHECK_EQ(c.call("events.subscribe", {{"events", json::array()}})["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.call("events.unsubscribe", {{"events", json::array()}})["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.call("events.subscribe", {{"events", {"bad pattern!"}}})["error"]["code"], "INVALID_REQUEST");

    auto job = c.call("diagnostics.getReport", json::object(), {}, std::string("report-1"));
    REQUIRE(TestClient::code_of(job) == "OK");
    const std::string id = job["result"]["job_id"];
    auto again = c.call("diagnostics.getReport", json::object(), {}, std::string("report-1"));
    CHECK_EQ(again["result"]["job_id"], id);
    auto done = env.rt->jobs().wait(id, 3000);
    REQUIRE(done.has_value());
    CHECK(done->state == JobState::Completed);
    CHECK(std::filesystem::exists(env.dir.path + "/diagnostics/" + (*done->result)["file"].get<std::string>()));
    CHECK_EQ(c.call("jobs.get", {{"job_id", id}})["result"]["state"], "completed");
    CHECK_EQ(c.call("jobs.cancel", {{"job_id", id}})["error"]["code"], "CONFLICT");
    CHECK_EQ(c.call("jobs.get", {{"job_id", "job-x"}})["error"]["code"], "NOT_FOUND");
    CHECK(c.call("jobs.list", {{"limit", 1}})["result"]["jobs"].size() == 1);

    auto pj = c.call("plugins.setEnabled", {{"id", "sim.overlay"}, {"enabled", false}});
    REQUIRE(TestClient::code_of(pj) == "OK");
    REQUIRE(env.rt->jobs().wait(pj["result"]["job_id"], 3000).has_value());
    CHECK_EQ(c.call("plugins.getInfo", {{"id", "sim.overlay"}})["result"]["enabled"], false);

    // Event envelopes: monotonic seq, unique ids, correlation id = job id.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto completed = c.events("job.completed");
    REQUIRE(completed.size() >= 2);
    CHECK_EQ(completed[0]["correlation_id"], id);
    CHECK_EQ(completed[0]["payload"]["job_id"], id);
    std::uint64_t last = 0;
    std::set<std::string> ids;
    for (auto& m : c.conn->messages())
        if (m.value("type", "") == "event") {
            CHECK(m["seq"].get<std::uint64_t>() > last);
            last = m["seq"];
            CHECK(ids.insert(m["event_id"].get<std::string>()).second);
        }
    CHECK(c.events("game.started").empty());  // not subscribed
    CHECK_EQ(c.call("events.unsubscribe")["result"]["subscribed"].size(), 0u);
}

TEST(platform_events_reach_subscribers) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    c.call("events.subscribe", {{"events", {"game.*"}}});
    host::host_emit_event(*env.rt->platform().events, {"game.started", {{"title_id", "SIMU00002"}}});
    auto ev = c.events("game.started");
    REQUIRE(ev.size() == 1);
    CHECK_EQ(ev[0]["payload"]["title_id"], "SIMU00002");
    CHECK_EQ(ev[0]["source"], "platform");
}

TEST(deadline_exceeded) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK_EQ(TestClient::code_of(c.call("system.getHealth", json::object(), 10)), "OK");
    // A slow health check (simulated by moving the manual clock) blows the deadline.
    env.rt->diagnostics().add_check([&] {
        env.clock.advance(50);
        return HealthCheck{"slow", HealthStatus::Ok, "slow check"};
    });
    auto r = c.call("system.getHealth", json::object(), 10);
    CHECK_EQ(r["error"]["code"], "DEADLINE_EXCEEDED");
    CHECK_EQ(r["error"]["retryable"], true);
    CHECK_EQ(TestClient::code_of(c.call("system.getHealth", json::object(), 1000)), "OK");
}

TEST(admin_device_management_and_revocation) {
    nht::Env env;
    env.approve = true;
    REQUIRE(env.rt != nullptr);
    TestClient admin(env.bridge());
    auto acred = admin.pair(env, "desktop", {"READ_SYSTEM", "ADMIN_OPERATIONS"});
    REQUIRE(TestClient::code_of(admin.login(*acred)) == "OK");
    TestClient tv(env.bridge(), "192.0.2.20");
    env.approve = false;
    auto tcred = tv.pair(env, "tv");
    REQUIRE(TestClient::code_of(tv.login(*tcred)) == "OK");
    auto list = admin.call("auth.devices.list")["result"]["devices"];
    CHECK_EQ(list.size(), 2u);
    for (auto& d : list) CHECK(!d.contains("secret"));
    CHECK_EQ(tv.call("auth.devices.list")["error"]["code"], "PERMISSION_DENIED");
    CHECK_EQ(admin.call("auth.devices.revoke", {{"device_id", tcred->device_id}})["result"]["revoked"], tcred->device_id);
    CHECK(tv.conn->closed);
    CHECK_EQ(tv.conn->close_code, 1008);
    CHECK_EQ(admin.call("auth.devices.revoke", {{"device_id", "d-none"}})["error"]["code"], "NOT_FOUND");
    // A revoked device cannot log in again.
    TestClient tv2(env.bridge(), "192.0.2.21");
    CHECK_EQ(TestClient::code_of(tv2.login(*tcred)), "UNAUTHENTICATED");
    // Revoking itself: the answer arrives before the connection is closed.
    CHECK(!admin.conn->closed);
    auto self = admin.call("auth.devices.revoke", {{"device_id", acred->device_id}});
    CHECK_EQ(self["result"]["revoked"], acred->device_id);
    CHECK(admin.conn->closed);
    CHECK_EQ(admin.conn->close_code, 1008);
}

TEST(session_events_and_sessions_list) {
    nht::Env env;
    env.approve = true;
    REQUIRE(env.rt != nullptr);
    // `old` logs in first, so its hour ends while the observer's session is still valid.
    TestClient old(env.bridge(), "192.0.2.30");
    auto ocred = old.pair(env, "tv");
    REQUIRE(TestClient::code_of(old.login(*ocred)) == "OK");
    const std::string old_sid = old.call("sessions.getActive")["result"]["session_id"];
    env.clock.advance(1'000);
    TestClient obs(env.bridge());
    auto obs_cred = obs.pair(env, "desktop", {"READ_SYSTEM", "ADMIN_OPERATIONS"});
    REQUIRE(obs_cred.has_value());
    auto login = obs.login(*obs_cred);
    REQUIRE(TestClient::code_of(login) == "OK");
    int supported = 0;
    for (auto& cap : login["result"]["capabilities"])
        if (cap["id"] == "events.session.started" || cap["id"] == "events.session.ended") supported += cap["supported"] == true;
    CHECK_EQ(supported, 2);
    obs.call("events.subscribe", {{"events", {"session.*", "device.disconnected"}}});
    auto count = [&](const std::string& event, const std::string& key, const std::string& value) {
        int n = 0;
        for (auto& ev : obs.events(event)) n += ev["payload"][key] == value;
        return n;
    };

    // session.started names the session as sessions.list does; a connection without login is no session.
    TestClient anon(env.bridge(), "192.0.2.31");
    std::string a_sid, a_dev;
    {
        TestClient a(env.bridge(), "192.0.2.32");
        auto acred = a.pair(env, "tv");
        REQUIRE(TestClient::code_of(a.login(*acred)) == "OK");
        a_sid = a.call("sessions.getActive")["result"]["session_id"];
        a_dev = acred->device_id;
        auto started = obs.events("session.started");
        REQUIRE(started.size() == 1);
        CHECK_EQ(started[0]["payload"]["session_id"], a_sid);
        CHECK_EQ(started[0]["payload"]["device_id"], a_dev);
        auto list = obs.call("sessions.list")["result"]["sessions"];
        CHECK_EQ(list.size(), 3u);  // old, obs, a
        for (auto& s : list) CHECK(s.contains("device_id") && s["active"] == true && s["started_at"].is_string());
    }  // a's connection closes
    CHECK_EQ(count("session.ended", "session_id", a_sid), 1);
    CHECK_EQ(count("device.disconnected", "device_id", a_dev), 1);

    // Revocation: gone from sessions.list at once; session.ended when its connection has closed.
    TestClient r(env.bridge(), "192.0.2.33");
    auto rcred = r.pair(env, "tv");
    REQUIRE(TestClient::code_of(r.login(*rcred)) == "OK");
    const std::string r_sid = r.call("sessions.getActive")["result"]["session_id"];
    CHECK_EQ(TestClient::code_of(obs.call("auth.devices.revoke", {{"device_id", rcred->device_id}})), "OK");
    CHECK(r.conn->closed);
    CHECK_EQ(obs.call("sessions.list")["result"]["sessions"].size(), 2u);
    env.bridge().on_close(r.id);  // what the transport does once the socket is closed
    CHECK_EQ(count("session.ended", "session_id", r_sid), 1);
    CHECK_EQ(count("device.disconnected", "device_id", rcred->device_id), 1);

    // Expiry: unlisted once the hour is over; session.ended when a signed request finds it expired, and only once.
    env.clock.advance(3600'000 - 1'000);
    CHECK_EQ(obs.call("sessions.list")["result"]["sessions"].size(), 1u);
    CHECK_EQ(count("session.ended", "session_id", old_sid), 0);
    CHECK_EQ(old.call("system.getStatus")["error"]["code"], "SESSION_EXPIRED");
    CHECK_EQ(count("session.ended", "session_id", old_sid), 1);
    env.bridge().on_close(old.id);
    CHECK_EQ(count("session.ended", "session_id", old_sid), 1);
    CHECK_EQ(count("device.disconnected", "device_id", ocred->device_id), 1);
    CHECK_EQ(obs.events("session.started").size(), 2u);  // a and r; nothing for anon
}

TEST(device_registry_persists_and_is_private) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(cred.has_value());
    auto st = std::filesystem::status(env.dir.path + "/devices.json");
    CHECK((st.permissions() & std::filesystem::perms::others_read) == std::filesystem::perms::none);
    CHECK((st.permissions() & std::filesystem::perms::group_read) == std::filesystem::perms::none);
    bridge::AuthManager again(env.dir.path + "/devices.json", *env.rt->platform().notifier, env.clock, env.rt->log(),
                              Config::Security{});
    CHECK(again.load().is_ok());
    CHECK_EQ(again.devices().size(), 1u);
    // Secrets never reach the log.
    auto logs = read_file(env.dir.path + "/logs/nova.log").value();
    CHECK(logs.find(cred->secret) == std::string::npos);
    CHECK(logs.find(env.last_code) == std::string::npos);
}

NHT_MAIN()
