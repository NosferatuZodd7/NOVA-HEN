// SPDX-License-Identifier: GPL-3.0-or-later
// Bridge managers and methods over the in-process connection.
#include <atomic>
#include <set>
#include <thread>

#include "nova_hen/common/fs.hpp"

#include "nova_hen/bridge/rate_limiter.hpp"
#include "nova_hen/common/bounds.hpp"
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
    auto tv = PermissionManager::grant(P::ClientKind::Tv, P::default_scopes(P::ClientKind::Tv), false);
    CHECK(tv == P::default_scopes(P::ClientKind::Tv));
    CHECK(PermissionManager::grant(P::ClientKind::Tv, {}, false).empty());  // the caller resolves "default"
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
    // The published apps compare bridge_version with a manifest's "version"; the full version has its own key.
    CHECK_EQ(hello["payload"]["bridge_version"], NOVA_HEN_VERSION);
    CHECK_EQ(hello["payload"]["bridge_release"], NOVA_HEN_ANNOUNCED);
    auto info = c.call("system.getInfo");
    CHECK_EQ(TestClient::code_of(info), "OK");
    CHECK_EQ(info["result"]["platform"], "host");
    CHECK_EQ(info["result"]["bridge_version"], NOVA_HEN_VERSION);
    CHECK_EQ(info["result"]["bridge_release"], NOVA_HEN_ANNOUNCED);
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
    CHECK_EQ(TestClient::code_of(c.login(*cred)), "CONFLICT");  // one login per connection
    CHECK(login["result"]["capabilities"].is_array());

    auto info = c.call("system.getInfo");
    CHECK_EQ(info["result"]["bridge_release"], NOVA_HEN_ANNOUNCED);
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
    CHECK_EQ(c.call("profiles.list")["result"]["active_profile"], "default");  // Appendix B
    CHECK_EQ(c.call("profiles.apply", {{"id", "default"}})["result"]["active_profile"], "default");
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
    // PROTOCOL.md 3.1: support, then scope, then availability.
    CHECK_EQ(c.call("plugins.setEnabled", {{"id", "x"}, {"enabled", false}})["error"]["code"], "CAPABILITY_UNSUPPORTED");
    TestClient narrow(env.bridge(), "192.0.2.21");
    auto ncred = narrow.pair(env, "tv", {"READ_SYSTEM"});
    REQUIRE(ncred.has_value());
    REQUIRE(TestClient::code_of(narrow.login(*ncred)) == "OK");
    CHECK_EQ(narrow.call("games.getActive")["error"]["code"], "PERMISSION_DENIED");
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
    auto all_jobs = c.call("jobs.list", {{"limit", 1}})["result"];  // Appendix B: not paginated
    CHECK_EQ(all_jobs["jobs"].size(), env.rt->jobs().list().size());
    CHECK(!all_jobs.contains("next_cursor"));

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
    CHECK_EQ(tv.conn->close_reason, "revoked");
    auto notice = tv.conn->messages().back();  // §4.2: id-null UNAUTHENTICATED before the close
    CHECK(notice["id"].is_null());
    CHECK_EQ(notice["error"]["code"], "UNAUTHENTICATED");
    CHECK_EQ(admin.call("auth.devices.list")["result"]["devices"].size(), 1u);  // revoked devices are not listed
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
    // Never published, so never claimed: apps poll system.getHealth.
    int health_unsupported = 0;
    for (auto& cap : login["result"]["capabilities"])
        if (cap["id"] == "events.system.health_changed") health_unsupported += cap["supported"] == false && cap["available"] == false;
    CHECK_EQ(health_unsupported, 1);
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

TEST(revoking_its_own_device_needs_no_admin) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient tv(env.bridge());
    auto cred = tv.pair(env, "tv");
    REQUIRE(TestClient::code_of(tv.login(*cred)) == "OK");
    TestClient other(env.bridge(), "192.0.2.21");
    auto ocred = other.pair(env, "tv");
    REQUIRE(TestClient::code_of(other.login(*ocred)) == "OK");
    TestClient tv2(env.bridge(), "192.0.2.22");  // a second connection of the same device
    REQUIRE(TestClient::code_of(tv2.login(*cred)) == "OK");
    CHECK_EQ(tv.call("auth.devices.revoke", {{"device_id", ocred->device_id}})["error"]["code"], "PERMISSION_DENIED");
    CHECK_EQ(tv.call("auth.devices.list")["error"]["code"], "PERMISSION_DENIED");
    CHECK_EQ(tv.call("auth.devices.revoke", {{"device_id", cred->device_id}})["result"]["revoked"], cred->device_id);
    CHECK(tv.conn->closed && tv2.conn->closed && !other.conn->closed);
    CHECK_EQ(tv.conn->close_code, 1008);
    TestClient again(env.bridge(), "192.0.2.23");
    CHECK_EQ(TestClient::code_of(again.login(*cred)), "UNAUTHENTICATED");
}

TEST(unknown_scope_names_are_ignored_when_pairing) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    auto granted = [&](std::vector<std::string> scopes, const std::string& remote) {
        TestClient c(env.bridge(), remote);
        auto cred = c.pair(env, "tv", std::move(scopes));
        return cred ? c.granted : json("pairing failed");
    };
    CHECK_EQ(granted({"READ_SYSTEM", "FUTURE_SCOPE"}, "192.0.2.21"), json({"READ_SYSTEM"}));
    CHECK_EQ(granted({"FUTURE_SCOPE"}, "192.0.2.22"), json::array());  // only unknown names: no scope
    CHECK_EQ(granted({}, "192.0.2.23").size(), P::default_scopes(P::ClientKind::Tv).to_strings().size());
}

TEST(subscription_limit_leaves_the_set_unchanged) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    auto names = [](const std::string& prefix, int n) {
        json a = json::array();
        for (int i = 0; i < n; ++i) a.push_back(prefix + ".e" + std::to_string(i));
        return a;
    };
    CHECK_EQ(c.call("events.subscribe", {{"events", names("a", 32)}})["result"]["subscribed"].size(), 32u);
    CHECK_EQ(c.call("events.subscribe", {{"events", names("b", 9)}})["result"]["subscribed"].size(), 41u);
    CHECK_EQ(c.call("events.subscribe", {{"events", names("c", 30)}})["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.call("events.unsubscribe", {{"events", {"none.x"}}})["result"]["subscribed"].size(), 41u);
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

TEST(event_seq_increases_on_every_connection_with_concurrent_publishers) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    c.call("events.subscribe", {{"events", {"system.*"}}});
    std::vector<std::thread> publishers;
    for (int t = 0; t < 4; ++t)
        publishers.emplace_back([&env] {
            for (int i = 0; i < 300; ++i) env.rt->bus().publish(BusEvent{"system.warning", {{"title", "t"}, {"message", "m"}}});
        });
    for (auto& t : publishers) t.join();
    std::uint64_t last = 0, out_of_order = 0, n = 0;
    for (auto& m : c.conn->messages()) {
        if (m.value("type", "") != "event") continue;
        out_of_order += m["seq"].get<std::uint64_t>() <= last;
        last = m["seq"].get<std::uint64_t>();
        ++n;
    }
    CHECK_EQ(out_of_order, 0u);  // PROTOCOL.md 2: seq is monotonic per Bridge, so per connection too
    CHECK_EQ(n, 1201u);          // hello + 1200 warnings
}

TEST(job_results_need_the_starting_methods_scope) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient owner(env.bridge(), "192.0.2.50");
    auto ocred = owner.pair(env, "desktop", {"READ_SYSTEM", "READ_DIAGNOSTICS"});
    REQUIRE(TestClient::code_of(owner.login(*ocred)) == "OK");
    TestClient other(env.bridge(), "192.0.2.51");
    auto xcred = other.pair(env, "desktop", {"READ_SYSTEM", "MANAGE_JOBS"});  // no READ_DIAGNOSTICS
    REQUIRE(TestClient::code_of(other.login(*xcred)) == "OK");
    for (auto* c : {&owner, &other}) c->call("events.subscribe", {{"events", {"job.completed"}}});
    const std::string id = owner.call("diagnostics.getReport")["result"]["job_id"];
    REQUIRE(env.rt->jobs().wait(id, 3000).has_value());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    // §7: jobs are global, their result is not.
    CHECK(owner.call("jobs.get", {{"job_id", id}})["result"].contains("result"));
    auto seen = other.call("jobs.get", {{"job_id", id}})["result"];
    CHECK_EQ(seen["state"], "completed");
    CHECK(!seen.contains("result"));
    const json listed = other.call("jobs.list")["result"]["jobs"];
    for (auto& j : listed) CHECK(!j.contains("result"));
    REQUIRE(owner.events("job.completed").size() == 1);
    REQUIRE(other.events("job.completed").size() == 1);
    CHECK(owner.events("job.completed")[0]["payload"].contains("result"));
    CHECK(!other.events("job.completed")[0]["payload"].contains("result"));
    CHECK_EQ(owner.events("job.completed")[0]["seq"], other.events("job.completed")[0]["seq"]);  // one event
    // jobs.cancel needs MANAGE_JOBS and the starting method's scope.
    CHECK_EQ(other.call("jobs.cancel", {{"job_id", id}})["error"]["code"], "PERMISSION_DENIED");
}

// PROTOCOL.md §7: the answer to a cancel may still say running; the job then always ends as cancelled.
TEST(cancelling_a_job_that_runs_answers_running_and_ends_cancelled) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    std::atomic<bool> inside{false}, go{false};
    env.rt->diagnostics().add_report_section("slow", [&] {
        inside = true;
        while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return json();
    });
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "READ_DIAGNOSTICS", "MANAGE_JOBS"});
    REQUIRE(cred.has_value() && TestClient::code_of(c.login(*cred)) == "OK");
    c.call("events.subscribe", {{"events", {"job.*"}}});
    const std::string id = c.call("diagnostics.getReport")["result"]["job_id"];
    while (!inside) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    for (int i = 0; i < 2; ++i) CHECK_EQ(c.call("jobs.cancel", {{"job_id", id}})["result"]["state"], "running");
    CHECK(c.events("job.cancelled").empty());
    go = true;  // the last section: the report itself goes on to its end
    REQUIRE(env.rt->jobs().wait(id, 3000).has_value());
    const json job = c.call("jobs.get", {{"job_id", id}})["result"];
    CHECK(job["state"] == "cancelled" && !job.contains("result"));
    CHECK_EQ(c.call("jobs.cancel", {{"job_id", id}})["error"]["code"], "CONFLICT");
    for (int i = 0; i < 300 && c.events("job.cancelled").empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK_EQ(c.events("job.cancelled").size(), 1u);
    CHECK(c.events("job.completed").empty());
}

// Appendix B: a full history drops its oldest finished job for a new one, here the job just cancelled.
TEST(cancelling_a_job_that_leaves_the_history_at_once_is_not_found) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    std::atomic<bool> go{false};
    env.rt->diagnostics().add_report_section("slow", [&] {
        while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return json();
    });
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "READ_DIAGNOSTICS", "MANAGE_JOBS"});
    REQUIRE(cred.has_value() && TestClient::code_of(c.login(*cred)) == "OK");
    std::string id;
    for (std::size_t i = 0; i < kMaxJobs; ++i) {
        auto j = env.rt->jobs().submit("diagnostics.report", json::object());
        REQUIRE(j.is_ok());
        id = j.value().job_id;
    }
    bool pushed_out = false;
    const auto sub = env.rt->bus().subscribe("job.cancelled", [&](const BusEvent&) {
        if (!pushed_out) pushed_out = env.rt->jobs().submit("diagnostics.report", json::object()).is_ok();
    });
    CHECK_EQ(TestClient::code_of(c.call("jobs.cancel", {{"job_id", id}})), "NOT_FOUND");
    CHECK(pushed_out);
    env.rt->bus().unsubscribe(sub);
    go = true;
}

TEST(appendix_b_result_shapes) {
    nht::Env env;
    env.approve = true;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "READ_DIAGNOSTICS", "MANAGE_PROFILES", "ADMIN_OPERATIONS"});
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK_EQ(c.call("profiles.reset")["result"], json({{"active_profile", "default"}}));
    env.rt->bus().publish(BusEvent{"system.warning", {{"title", "t"}, {"message", "m"}}});
    const std::string nid = c.call("notifications.list")["result"]["notifications"][0]["id"];
    CHECK_EQ(c.call("notifications.acknowledge", {{"id", nid}})["result"], json({{"id", nid}, {"acknowledged", true}}));
    env.rt->log().set_level(LogLevel::Trace);
    env.rt->log().log(LogLevel::Trace, "test", "a trace line");
    auto logs = c.call("diagnostics.getLogs", {{"level", "debug"}})["result"]["items"];
    bool trace_seen = false;
    for (auto& l : logs) {
        CHECK(l["level"] == "debug" || l["level"] == "info" || l["level"] == "warn" || l["level"] == "error");
        trace_seen = trace_seen || l["message"] == "a trace line";
    }
    CHECK(trace_seen);  // trace is reported as debug and kept by a debug filter
    CHECK_EQ(c.call("diagnostics.getLogs", {{"level", "trace"}})["error"]["code"], "INVALID_REQUEST");
    // Appendix B bounds: at most 100 notifications (oldest dropped first), each item within 2 KiB.
    for (int i = 0; i < 120; ++i)
        env.rt->bus().publish(BusEvent{"system.warning", {{"title", std::string(500, '"')}, {"message", "w" + std::to_string(i) + std::string(5000, '\\')}}});
    const json notes = c.call("notifications.list")["result"]["notifications"];
    CHECK_EQ(notes.size(), kMaxNotifications);
    CHECK_EQ(notes.back()["message"].get<std::string>().substr(0, 4), "w119");
    for (const auto& n : notes) CHECK(fits_list_item(n));
}

TEST(client_name_counts_code_points_and_is_cleaned) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    std::string a64;
    for (int i = 0; i < 64; ++i) a64 += "\xc3\xa3";  // U+00E3: 64 code points, 128 bytes
    auto begin = [](TestClient& c, const std::string& name) {
        return c.call("auth.pair.begin", {{"client_name", name}, {"client_kind", "tv"}, {"client_nonce", P::generate_nonce()}});
    };
    {
        TestClient a(env.bridge());
        CHECK_EQ(TestClient::code_of(begin(a, a64 + "\xc3\xa3")), "INVALID_REQUEST");
        CHECK_EQ(TestClient::code_of(begin(a, a64)), "OK");
        CHECK_EQ(env.last_pair_client, a64);
    }  // closing the connection cancels its pairing (§4.2)
    TestClient b(env.bridge());
    // C0 (ESC), C1 (U+0085), DEL, RLO (U+202E) and LRI (U+2066) are removed before display and logging.
    CHECK_EQ(TestClient::code_of(begin(b, "tv\x1b[2J\xc2\x85\x7f-\xe2\x80\xae" "evil\xe2\x81\xa6")), "OK");
    CHECK_EQ(env.last_pair_client, "tv[2J-evil");
    TestClient c(env.bridge());
    CHECK_EQ(TestClient::code_of(begin(c, "\x1b\xe2\x80\xae")), "INVALID_REQUEST");  // nothing left after cleaning
}
