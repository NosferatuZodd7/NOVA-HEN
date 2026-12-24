// SPDX-License-Identifier: GPL-3.0-or-later
// Security tests: unauthenticated access, bad proofs, expiry, revocation,
// scope denial, malformed/oversized messages, replay, rate limits, lockout.
#include "nova_hen_test.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <thread>

#include "nova_hen/platform/pairing_toast.hpp"

using namespace nova::hen;
using nht::TestClient;
using nlohmann::json;
namespace P = nova::protocol;

namespace {
std::string begin(TestClient& c, const std::string& nonce, json scopes = json::array()) {
    auto r = c.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "tv"}, {"requested_scopes", scopes}, {"client_nonce", nonce}});
    return TestClient::code_of(r) == "OK" ? r["result"]["pairing_id"].get<std::string>() : TestClient::code_of(r);
}
}  // namespace

TEST(unauthenticated_calls_are_rejected) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    for (const char* m : {"system.getStatus", "system.getCapabilities", "games.getActive", "jobs.list",
                          "auth.devices.list", "diagnostics.getLogs", "events.subscribe"})
        CHECK_EQ(c.call(m)["error"]["code"], "UNAUTHENTICATED");
}

TEST(wrong_login_proof_and_unknown_device) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(cred.has_value());
    auto r = c.login(*cred, /*corrupt_proof=*/true);
    CHECK_EQ(r["error"]["code"], "UNAUTHENTICATED");
    CHECK_EQ(TestClient::code_of(c.login({"d-unknown", cred->secret})), "UNAUTHENTICATED");
    CHECK(!c.logged_in);
    // A proof for another connection's server_nonce does not work here.
    TestClient other(env.bridge(), "192.0.2.30");
    const std::string nonce = P::generate_nonce();
    std::string proof = *P::login_proof(cred->secret, c.server_nonce, nonce);
    auto x = other.call("auth.login", {{"device_id", cred->device_id}, {"client_nonce", nonce}, {"proof", proof}});
    CHECK_EQ(x["error"]["code"], "UNAUTHENTICATED");
}

TEST(failed_logins_are_rate_limited_per_address) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge(), "192.0.2.40");
    auto cred = c.pair(env, "tv");
    REQUIRE(cred.has_value());
    for (int i = 0; i < 5; ++i) CHECK_EQ(TestClient::code_of(c.login(*cred, true)), "UNAUTHENTICATED");
    auto r = c.login(*cred);  // correct proof, but the address is blocked
    CHECK_EQ(r["error"]["code"], "RATE_LIMITED");
    CHECK(r["error"]["details"]["retry_after_ms"].get<int>() > 0);
    TestClient other(env.bridge(), "192.0.2.41");
    CHECK_EQ(TestClient::code_of(other.login(*cred)), "OK");
    env.clock.advance(60'000);
    CHECK_EQ(TestClient::code_of(c.login(*cred)), "OK");
}

TEST(session_expires_after_one_hour) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    env.clock.advance(3599'000);
    CHECK_EQ(TestClient::code_of(c.call("system.getStatus")), "OK");
    c.call("events.subscribe", {{"events", {"job.*"}}});
    std::size_t seen = c.conn->messages().size();
    env.rt->bus().publish(nova::hen::BusEvent{"job.started", {{"job_id", "j-x"}}});
    CHECK_EQ(c.conn->messages().size(), seen + 1);  // delivered while the session is valid
    env.clock.advance(2'000);
    // No events after the lifetime, even before the session is ended.
    seen = c.conn->messages().size();
    env.rt->bus().publish(nova::hen::BusEvent{"job.started", {{"job_id", "j-x"}}});
    CHECK_EQ(c.conn->messages().size(), seen);
    // A correctly signed request read before tick() ended it: SESSION_EXPIRED with its id, not executed, then
    // the close (§4.3).
    const std::size_t jobs_before = env.rt->jobs().list().size();
    auto r = c.call("diagnostics.getReport");
    CHECK_EQ(r["error"]["code"], "SESSION_EXPIRED");
    CHECK_EQ(r["error"]["retryable"], false);
    CHECK_EQ(env.rt->jobs().list().size(), jobs_before);
    CHECK(c.conn->closed);
    CHECK_EQ(c.conn->close_code, 1008);
    CHECK_EQ(c.conn->close_reason, "expired");
}

TEST(session_expiry_is_announced_without_a_request) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge(), "192.0.2.40"), watcher(env.bridge(), "192.0.2.41");
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    env.clock.advance(1'000);
    REQUIRE(TestClient::code_of(watcher.login(*cred)) == "OK");  // logs in later, so it outlives `c`
    watcher.call("events.subscribe", {{"events", {"session.ended"}}});
    env.clock.advance(3599'000);
    env.bridge().tick(c.id);
    env.bridge().tick(watcher.id);
    // §4.3: an unsolicited id-null SESSION_EXPIRED, session.ended, then close 1008 "expired".
    auto msgs = c.conn->messages();
    REQUIRE(!msgs.empty());
    CHECK(msgs.back()["id"].is_null());
    CHECK_EQ(msgs.back()["error"]["code"], "SESSION_EXPIRED");
    CHECK(c.conn->closed);
    CHECK_EQ(c.conn->close_code, 1008);
    CHECK_EQ(c.conn->close_reason, "expired");
    CHECK(!watcher.conn->closed);
    auto ended = watcher.events("session.ended");
    REQUIRE(ended.size() == 1);
    CHECK_EQ(ended[0]["payload"]["session_id"], "c" + std::to_string(c.id));
    env.bridge().on_close(c.id);  // the transport's close: no second session.ended
    CHECK_EQ(watcher.events("session.ended").size(), 1u);
}

TEST(pre_login_idle_timeout_spares_a_pending_pairing) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient idle(env.bridge(), "192.0.2.42"), pairing(env.bridge(), "192.0.2.43");
    json b = pairing.call("auth.pair.begin", {{"client_name", "slow-typist"}, {"client_kind", "tv"},
                                              {"requested_scopes", json::array()}, {"client_nonce", P::generate_nonce()}});
    REQUIRE(TestClient::code_of(b) == "OK");
    env.clock.advance(29'000);
    env.bridge().tick(idle.id);
    CHECK(!idle.conn->closed);
    env.clock.advance(1'000);
    env.bridge().tick(idle.id);
    env.bridge().tick(pairing.id);
    CHECK(idle.conn->closed);  // §1: 30 s without login
    CHECK_EQ(idle.conn->close_code, 1008);
    CHECK_EQ(idle.conn->close_reason, "idle");
    CHECK(!pairing.conn->closed);  // its pairing is pending
    env.clock.advance(89'000);     // 119 s: still pending (the transport ticks twice a second)
    env.bridge().tick(pairing.id);
    env.clock.advance(2'000);      // the pairing (120 s) has expired: the 30 s start again
    env.bridge().tick(pairing.id);
    CHECK(!pairing.conn->closed);
    env.clock.advance(28'000);
    env.bridge().tick(pairing.id);
    CHECK(pairing.conn->closed);
    CHECK_EQ(pairing.conn->close_reason, "idle");
}

TEST(expired_session_with_bad_signature_is_replay) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    env.clock.advance(3601'000);
    c.key[0] ^= 1;  // signature check comes first
    CHECK_EQ(c.call("system.getStatus")["error"]["code"], "REPLAY_DETECTED");
    CHECK(c.conn->closed);
}

TEST(revoked_device_session_is_closed) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK(env.bridge().auth().revoke(cred->device_id));  // local console action
    CHECK(c.conn->closed);
    CHECK_EQ(c.conn->close_code, 1008);
    CHECK_EQ(c.conn->close_reason, "revoked");
    CHECK(c.conn->messages().back()["id"].is_null());
    CHECK_EQ(c.conn->messages().back()["error"]["code"], "UNAUTHENTICATED");
}

TEST(scope_denial) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");  // tv: no MANAGE_* scopes
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK_EQ(c.call("jobs.cancel", {{"job_id", "x"}})["error"]["code"], "PERMISSION_DENIED");
    CHECK_EQ(c.call("profiles.apply", {{"id", "default"}})["error"]["code"], "PERMISSION_DENIED");
    CHECK_EQ(c.call("plugins.setEnabled", {{"id", "sim.overlay"}, {"enabled", false}})["error"]["code"], "PERMISSION_DENIED");
    // Another device needs ADMIN_OPERATIONS; its own does not (PROTOCOL.md 4.2, test_bridge).
    CHECK_EQ(c.call("auth.devices.revoke", {{"device_id", "dev-someone-else"}})["error"]["code"], "PERMISSION_DENIED");
}

TEST(elevated_scopes_need_console_approval) {
    nht::Env env;  // approve = false
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "ADMIN_OPERATIONS", "MANAGE_PLUGINS"});
    REQUIRE(cred.has_value());
    CHECK(c.granted == json({"READ_SYSTEM"}));
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK_EQ(c.call("auth.devices.list")["error"]["code"], "PERMISSION_DENIED");
}

TEST(pairing_lockout_after_three_wrong_proofs) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    const std::string nonce = P::generate_nonce();
    std::string pid = begin(c, nonce);
    REQUIRE(pid.rfind("p-", 0) == 0);
    std::string wrong = env.last_code == "000000" ? "111111" : "000000";
    auto r1 = c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(wrong, pid, nonce)}});
    CHECK_EQ(r1["error"]["details"]["attempts_left"], 2);
    c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(wrong, pid, nonce)}});
    auto r3 = c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(wrong, pid, nonce)}});
    CHECK_EQ(r3["error"]["details"]["attempts_left"], 0);
    // Even the right code is useless now: the pairing is gone.
    auto r4 = c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(env.last_code, pid, nonce)}});
    CHECK_EQ(r4["error"]["code"], "NOT_FOUND");
}

TEST(pairing_expires_after_120s_and_is_single_and_bound) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    TestClient intruder(env.bridge(), "192.0.2.66");
    const std::string nonce = P::generate_nonce();
    std::string pid = begin(c, nonce);
    CHECK_EQ(begin(intruder, P::generate_nonce()), "CONFLICT");  // one pending pairing at most
    auto busy = intruder.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "tv"},
                                                  {"client_nonce", P::generate_nonce()}});
    CHECK_EQ(busy["error"]["details"]["retry_after_ms"], 120'000);  // §4.2: the pending pairing's remaining lifetime
    // Another connection cannot complete it, even with the right code.
    auto stolen = intruder.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(env.last_code, pid, nonce)}});
    CHECK_EQ(stolen["error"]["code"], "NOT_FOUND");
    env.clock.advance(120'001);
    auto late = c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(env.last_code, pid, nonce)}});
    CHECK_EQ(late["error"]["code"], "NOT_FOUND");
    CHECK(begin(intruder, P::generate_nonce()).rfind("p-", 0) == 0);  // slot free again
}

TEST(unknown_pairing_id_is_not_found_and_not_counted) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    for (int i = 0; i < 8; ++i)
        CHECK_EQ(c.call("auth.pair.complete", {{"pairing_id", "p-unknown"}, {"proof", std::string(64, '0')}})["error"]["code"],
                 "NOT_FOUND");
    // Wrong proofs for a live pairing do count, together with failed logins (5 per minute).
    const std::string nonce = P::generate_nonce();
    std::string pid = begin(c, nonce);
    std::string wrong = env.last_code == "000000" ? "111111" : "000000";
    for (int i = 0; i < 3; ++i) c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(wrong, pid, nonce)}});
    for (int i = 0; i < 2; ++i)
        c.call("auth.login", {{"device_id", "d-none"}, {"client_nonce", P::generate_nonce()}, {"proof", std::string(64, '0')}});
    CHECK_EQ(c.call("auth.pair.complete", {{"pairing_id", "p-unknown"}, {"proof", std::string(64, '0')}})["error"]["code"],
             "RATE_LIMITED");
}

namespace {
struct NoRandom {  // simulates a console where the random source cannot be read
    NoRandom() { P::set_random_source([](void*, std::size_t) { return false; }); }
    ~NoRandom() { P::set_random_source({}); }
};
bool rng_check_failing(nht::Env& env) {
    const json health = env.rt->diagnostics().health();
    for (auto& c : health["checks"])
        if (c["id"] == "rng") return c["status"] == "failing";
    return false;
}
}  // namespace

TEST(no_random_source_at_startup_refuses_pairing_and_login) {
    std::optional<nht::Env> env;
    {
        NoRandom off;
        env.emplace();
    }
    REQUIRE(env->rt != nullptr);  // the Bridge still runs and says why it refuses
    CHECK(!env->bridge().rng_ok());
    CHECK(rng_check_failing(*env));
    TestClient c(env->bridge());
    CHECK(P::is_lower_hex(c.server_nonce, 32));  // hello stays well-formed
    auto b = c.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "tv"}, {"requested_scopes", json::array()},
                                        {"client_nonce", P::generate_nonce()}});
    CHECK_EQ(TestClient::code_of(b), "CAPABILITY_UNAVAILABLE");
    CHECK(b["error"]["message"].get<std::string>().find("random source") != std::string::npos);
    CHECK(env->last_code.empty());  // no pairing code was made or shown
    CHECK_EQ(TestClient::code_of(c.login({"d-any", std::string(64, 'a')})), "CAPABILITY_UNAVAILABLE");
}

TEST(random_source_failing_later_disables_pairing_and_login) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(cred.has_value());
    const std::string nonce = P::generate_nonce();
    json b;
    {
        NoRandom off;
        b = c.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "tv"}, {"requested_scopes", json::array()},
                                       {"client_nonce", nonce}});
    }
    CHECK_EQ(TestClient::code_of(b), "CAPABILITY_UNAVAILABLE");
    CHECK(!env.bridge().rng_ok());
    CHECK(rng_check_failing(env));
    CHECK_EQ(TestClient::code_of(c.login(*cred)), "CAPABILITY_UNAVAILABLE");  // stays off until restart
}

TEST(malformed_and_oversized_messages) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    CHECK_EQ(c.send_raw("{not json", "")["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.send_raw(R"({"protocol":"nova.bridge","version":"1.0","id":"a1"})", "a1")["error"]["code"], "INVALID_REQUEST");
    CHECK_EQ(c.send_raw(R"({"protocol":"nova.bridge","version":"2.0","id":"a2","method":"system.getInfo"})", "a2")["error"]["code"],
             "UNSUPPORTED_VERSION");
    CHECK_EQ(c.send_raw(R"({"protocol":"other","version":"1.0","id":"a3","method":"system.getInfo"})", "a3")["error"]["code"],
             "INVALID_REQUEST");
    CHECK_EQ(c.send_raw(R"({"protocol":"nova.bridge","version":"1.1","id":"a4","method":"system.getInfo","future":1})", "a4")["status"],
             "success");  // minor versions and unknown fields are accepted
    CHECK_EQ(c.call("auth.pair.begin", {{"client_name", 5}})["error"]["code"], "INVALID_REQUEST");
    // Envelope limits (PROTOCOL.md 2): id 1..64 chars in 0x21-0x7E, deadline_ms 1..3600000, idempotency_key 1..128.
    auto bad = c.send_raw(R"({"protocol":"nova.bridge","version":"1.0","id":"a b","method":"system.getInfo"})", "");
    CHECK_EQ(bad["error"]["code"], "INVALID_REQUEST");
    CHECK(bad["id"].is_null());
    for (const char* extra : {R"("deadline_ms":0)", R"("deadline_ms":3600001)"})
        CHECK_EQ(c.send_raw(std::string(R"({"protocol":"nova.bridge","version":"1.0","id":"a5","method":"system.getInfo",)") + extra + "}", "a5")["error"]["code"],
                 "INVALID_REQUEST");
    CHECK_EQ(c.send_raw(R"({"protocol":"nova.bridge","version":"1.0","id":"a6","method":"system.getInfo","idempotency_key":")" +
                            std::string(129, 'k') + "\"}", "a6")["error"]["code"],
             "INVALID_REQUEST");
    std::string big = R"({"protocol":"nova.bridge","version":"1.0","id":"big","method":"system.getInfo","params":{"x":")" +
                      std::string(300 * 1024, 'a') + "\"}}";
    c.send_raw(big, "");
    auto msgs = c.conn->messages();
    CHECK_EQ(msgs.back()["error"]["code"], "PAYLOAD_TOO_LARGE");
    CHECK(c.conn->closed);
    CHECK_EQ(c.conn->close_code, 1009);
}

TEST(replay_repeated_seq_closes) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    P::Request r;
    r.id = "s1";
    r.method = "system.getStatus";
    std::string signed1 = P::sign_request(r, 5, c.key);
    CHECK_EQ(c.send_raw(signed1, "s1")["status"], "success");
    r.id = "s2";
    CHECK_EQ(c.send_raw(P::sign_request(r, 5, c.key), "s2")["error"]["code"], "REPLAY_DETECTED");
    CHECK(c.conn->closed);
    CHECK_EQ(c.conn->close_reason, "replay");
}

TEST(replay_bad_or_missing_mac_closes) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient a(env.bridge());
    auto cred = a.pair(env, "tv");
    REQUIRE(TestClient::code_of(a.login(*cred)) == "OK");
    P::Request r;
    r.id = "m1";
    r.method = "system.getStatus";
    std::string text = P::sign_request(r, 1, a.key);
    text.replace(text.find("getStatus"), 9, "getHealth");  // tamper after signing
    CHECK_EQ(a.send_raw(text, "m1")["error"]["code"], "REPLAY_DETECTED");
    CHECK(a.conn->closed);

    TestClient b(env.bridge(), "192.0.2.50");
    REQUIRE(TestClient::code_of(b.login(*cred)) == "OK");
    r.id = "m2";
    CHECK_EQ(b.send_raw(P::encode(r), "m2")["error"]["code"], "REPLAY_DETECTED");  // no seq/mac

    // A message signed for one session is rejected by another (different session key).
    TestClient c1(env.bridge(), "192.0.2.51");
    TestClient c2(env.bridge(), "192.0.2.52");
    REQUIRE(TestClient::code_of(c1.login(*cred)) == "OK");
    REQUIRE(TestClient::code_of(c2.login(*cred)) == "OK");
    r.id = "m3";
    CHECK_EQ(c2.send_raw(P::sign_request(r, 1, c1.key), "m3")["error"]["code"], "REPLAY_DETECTED");
}

TEST(request_rate_limit_per_connection) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    int limited = 0;
    for (int i = 0; i < 45; ++i) limited += TestClient::code_of(c.call("system.getInfo")) == "RATE_LIMITED";
    CHECK_EQ(limited, 5);  // burst 40, clock frozen
    env.clock.advance(1000);
    CHECK_EQ(TestClient::code_of(c.call("system.getInfo")), "OK");
    TestClient other(env.bridge(), "192.0.2.60");
    CHECK_EQ(TestClient::code_of(other.call("system.getInfo")), "OK");  // per connection
}

TEST(no_secret_in_responses_after_pairing) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    for (const char* m : {"sessions.list", "sessions.getActive", "system.getInfo", "diagnostics.getLogs"}) {
        auto r = c.call(m);
        if (TestClient::code_of(r) == "OK") CHECK(r.dump().find(cred->secret) == std::string::npos);
    }
}

// On-screen pairing toast (CAPABILITY_FEASIBILITY.md §4.8). The console call itself is build-verified only.
TEST(pairing_toast_only_while_the_pairing_is_pending) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    {
        TestClient c(env.bridge());
        const std::string nonce = P::generate_nonce();
        std::string pid = begin(c, nonce);
        REQUIRE(env.toasts.size() == 1);  // one toast per pairing, never repeated
        CHECK(env.toasts[0]());
        c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(env.last_code, pid, nonce)}});
        CHECK(!env.toasts[0]());  // used: single use

        begin(c, P::generate_nonce());
        REQUIRE(env.toasts.size() == 2);
        CHECK(env.toasts[1]());
        env.clock.advance(120'001);
        CHECK(!env.toasts[1]());  // expired

        std::string pid3 = begin(c, P::generate_nonce());
        REQUIRE(env.toasts.size() == 3);
        std::string wrong = env.last_code == "000000" ? "111111" : "000000";
        for (int i = 0; i < 3; ++i) c.call("auth.pair.complete", {{"pairing_id", pid3}, {"proof", P::pairing_proof(wrong, pid3, nonce)}});
        CHECK(!env.toasts[2]());  // cancelled after too many attempts

        env.clock.advance(60'001);  // the wrong proofs above count towards the per-address limit
        begin(c, P::generate_nonce());
        REQUIRE(env.toasts.size() == 4);
        CHECK(env.toasts[3]());
    }
    CHECK(!env.toasts[3]());  // the connection that began it closed
    TestClient other(env.bridge(), "192.0.2.67");
    begin(other, P::generate_nonce());
    TestClient busy(env.bridge(), "192.0.2.68");
    CHECK_EQ(begin(busy, P::generate_nonce()), "CONFLICT");
    CHECK_EQ(env.toasts.size(), 5u);  // a refused pairing shows nothing
}

TEST(pairing_toast_runs_off_the_caller_thread_one_at_a_time) {
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    std::atomic<int> sent{0};
    std::promise<std::thread::id> sender;
    std::mutex mu;
    std::vector<std::string> outcomes;
    auto report = [&](const std::string& o) {
        std::lock_guard<std::mutex> lk(mu);
        outcomes.push_back(o);
    };
    auto reported = [&](std::size_t n) {
        for (int i = 0; i < 500; ++i) {
            {
                std::lock_guard<std::mutex> lk(mu);
                if (outcomes.size() >= n) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    PairingToast toast([&, gate](const std::string& text) {
        if (sent++ == 0) {
            sender.set_value(std::this_thread::get_id());
            gate.wait();  // a wedged console call
        }
        CHECK(text == "t");
        return 0;
    });
    CHECK(toast.post("t", [] { return true; }, report));  // returns while the call is still blocked
    CHECK(sender.get_future().get() != std::this_thread::get_id());
    CHECK(!toast.post("t", [] { return true; }, report));  // bounded: dropped while one is in flight
    REQUIRE(reported(1));
    CHECK_EQ(outcomes[0], "skipped (one already in flight)");
    release.set_value();
    REQUIRE(reported(2));
    CHECK_EQ(outcomes[1], "request returned 0x00000000");
    CHECK(toast.post("t", [] { return true; }, report));
    REQUIRE(reported(3));
    CHECK_EQ(sent.load(), 2);

    std::atomic<int> late{0};
    PairingToast closed([&](const std::string&) { return ++late; });
    CHECK(closed.post("t", [] { return false; }, report));  // expired or used before the thread ran
    REQUIRE(reported(4));
    CHECK_EQ(outcomes[3], "skipped (pairing no longer pending)");
    CHECK_EQ(late.load(), 0);
}

// The toast's outcome reaches the Bridge log as one line per pairing, never with the code or the client name.
TEST(pairing_toast_outcome_is_logged_without_the_code) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    const std::string client = "toast-client-q";
    auto r = c.call("auth.pair.begin", {{"client_name", client}, {"client_kind", "tv"}, {"requested_scopes", json::array()},
                                        {"client_nonce", P::generate_nonce()}});
    REQUIRE(TestClient::code_of(r) == "OK");
    REQUIRE(env.toasts.size() == 1 && env.toast_reports.size() == 1);
    const std::string code = env.last_code;
    auto lines = [&] {
        std::vector<std::string> out;
        for (const auto& rec : env.rt->log().recent(0, 100000, LogLevel::Trace))
            if (rec.message.rfind("pairing toast: ", 0) == 0) out.push_back(rec.message);
        return out;
    };
    auto wait_lines = [&](std::size_t n) {
        for (int i = 0; i < 500 && lines().size() < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return lines();
    };
    // The console backends' path, with a fake console call returning each status.
    for (int status : {0, static_cast<int>(0x80020003u)}) {
        PairingToast toast([status](const std::string&) { return status; });
        CHECK(toast.post("NOVA pairing code: " + code + " (for '" + client + "')", env.toasts[0], env.toast_reports[0]));
    }
    auto got = wait_lines(2);
    REQUIRE(got.size() == 2);
    CHECK(std::find(got.begin(), got.end(), "pairing toast: request returned 0x00000000") != got.end());
    CHECK(std::find(got.begin(), got.end(), "pairing toast: request returned 0x80020003") != got.end());

    env.clock.advance(120'001);  // expired before the toast thread ran
    PairingToast late([](const std::string&) { return 0; });
    CHECK(late.post("NOVA pairing code: " + code, env.toasts[0], env.toast_reports[0]));
    got = wait_lines(3);
    REQUIRE(got.size() == 3);
    CHECK_EQ(got[2], "pairing toast: skipped (pairing no longer pending)");

    for (const auto& rec : env.rt->log().recent(0, 100000, LogLevel::Trace)) {
        CHECK(rec.message.find(code) == std::string::npos);
        CHECK(rec.correlation_id.find(code) == std::string::npos);
        if (rec.message.rfind("pairing toast: ", 0) == 0) CHECK(rec.message.find(client) == std::string::npos);
    }
}

TEST(pairing_toast_on_the_host_without_a_toast_reports_unsupported) {
    nht::TempDir dir;
    host::HostOptions ho;
    ho.data_dir = dir.path;
    auto p = host::make_host_platform(ho);
    REQUIRE(p.is_ok());
    std::string outcome;
    bool asked = false;
    p.value().notifier->toast_pairing_code("c", "123456", [&] { asked = true; return true; }, [&](const std::string& o) { outcome = o; });
    CHECK_EQ(outcome, "not supported on this platform");
    CHECK(!asked);
}

// Draft 1.2 console.notify (nova-sdk PROTOCOL.md §10.3): off unless config features.notify; then a prefixed, cleaned
// text on the screen, at most 3 per device and 6 per console in 60 s, never logged. Host only; the console toast is build verified.
TEST(console_notify_is_off_by_default) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "NOTIFY_CONSOLE"});
    REQUIRE(cred.has_value());
    REQUIRE(TestClient::code_of(c.login(*cred)) == "OK");
    CHECK_EQ(TestClient::code_of(c.call("console.notify", {{"text", "hi"}})), "CAPABILITY_UNSUPPORTED");
    CHECK(env.screen.empty());
}

namespace {
nht::Env notify_env() {
    Config::Features f;
    f.notify = true;
    return nht::Env(nht::fixture_path(), -1, f);
}
// A new connection paired with NOTIFY_CONSOLE and logged in.
struct Notifying {
    TestClient c;
    nht::Credentials cred;
    explicit Notifying(nht::Env& env, const std::string& name = "test-client") : c(env.bridge()) {
        cred = c.pair(env, "tv", {"READ_SYSTEM", "NOTIFY_CONSOLE"}, name).value();
        c.login(cred);
    }
    json notify(const json& text) { return c.call("console.notify", {{"text", text}}); }
};
}  // namespace

TEST(console_notify_shows_clean_prefixed_text) {
    nht::Env env = notify_env();
    REQUIRE(env.rt != nullptr);
    TestClient plain(env.bridge(), "192.0.2.50");
    CHECK_EQ(TestClient::code_of(plain.call("console.notify", {{"text", "hi"}})), "UNAUTHENTICATED");
    auto no_scope = plain.pair(env, "desktop");
    REQUIRE(no_scope.has_value());
    REQUIRE(TestClient::code_of(plain.login(*no_scope)) == "OK");
    CHECK_EQ(TestClient::code_of(plain.call("console.notify", {{"text", "hi"}})), "PERMISSION_DENIED");
    Notifying d(env);
    CHECK(std::find(d.c.granted.begin(), d.c.granted.end(), "NOTIFY_CONSOLE") != d.c.granted.end());
    CHECK_EQ(TestClient::code_of(d.c.call("console.notify")), "INVALID_REQUEST");
    for (const json& bad : {json(""), json(5), json(nullptr), json({"a"}), json(std::string(121, 'x')), json("\x07\n  ")})
        CHECK_EQ(TestClient::code_of(d.notify(bad)), "INVALID_REQUEST");
    CHECK(env.screen.empty());
    CHECK_EQ(TestClient::code_of(d.notify(" Transfer\n done\xe2\x80\xae ")), "OK");
    // Data, never a format string: shown as it is.
    const std::string format = "%s%s%n %x %1$n %99999d {}";
    CHECK_EQ(TestClient::code_of(d.notify(format)), "OK");
    std::string longest;
    for (int i = 0; i < 120; ++i) longest += "\xe2\x9c\x93";
    CHECK_EQ(TestClient::code_of(d.notify(longest)), "OK");
    REQUIRE(env.screen.size() == 3);
    CHECK_EQ(env.screen[0], "NOVA (test-client): Transfer done");
    CHECK_EQ(env.screen[1], "NOVA (test-client): " + format);
    CHECK_EQ(env.screen[2], "NOVA (test-client): " + longest);
    int lines = 0;
    for (const auto& rec : env.rt->log().recent(0, 100000, LogLevel::Trace)) {
        CHECK(rec.message.find("Transfer") == std::string::npos && rec.message.find('%') == std::string::npos);
        lines += rec.component == "notify" && rec.message == "notice from " + d.cred.device_id + " (25 code points): request returned 0x00000000";
    }
    CHECK_EQ(lines, 1);
    auto caps = d.c.call("system.getCapabilities");
    bool found = false;
    for (const auto& cap : caps["result"]["capabilities"])
        if (cap["id"] == "console.notify") found = cap["supported"] == true && cap["version"] == "1.2" && cap["granted"] == true;
    CHECK(found);
}

TEST(console_notify_refuses_private_text_and_never_repeats_it) {
    nht::Env env = notify_env();
    REQUIRE(env.rt != nullptr);
    Notifying d(env);
    for (const std::string text : {"sent by user@example", "from 00:00:5e:00:53:01", "Connected to 192.0.2.10", "Connected to 2001:db8::1",
                                   "Saved to /data/a.pkg", "id 0011223344556677", "Disk AB12CD34EF", "Code 123456", "Code 123\n456"}) {
        auto r = d.notify(text);
        CHECK_EQ(TestClient::code_of(r), "INVALID_REQUEST");
        for (const auto& rec : env.rt->log().recent(0, 100000, LogLevel::Trace)) CHECK(rec.message.find(text) == std::string::npos);
        CHECK(r["error"].dump().find(text.substr(text.find(' ') + 1, 6)) == std::string::npos);
    }
    // Invalid UTF-8, raw or as a lone surrogate, is refused before the method sees it.
    P::Request rq;
    rq.id = "utf8";
    rq.method = "console.notify";
    rq.params = {{"text", "MARK"}};
    for (const std::string bad : {"\xff", "\\ud800"}) {
        std::string t = P::sign_request(rq, ++d.c.seq, d.c.key);
        t.replace(t.find("MARK"), 4, bad);
        d.c.send_raw(t, "");
        CHECK_EQ(TestClient::code_of(d.c.last), "INVALID_REQUEST");
    }
    CHECK(env.screen.empty());
    for (const char* ok : {"Transfer finished.", "Install finished.", "Test notice."}) CHECK_EQ(TestClient::code_of(d.notify(ok)), "OK");
}

// The name goes through the same check, but is left out instead of refusing the notice; the pairing toast keeps it.
TEST(console_notify_leaves_out_a_client_name_that_looks_private) {
    nht::Env env = notify_env();
    REQUIRE(env.rt != nullptr);
    for (const std::string name : {"PC 192.0.2.10", "app 123\n456", "   ", "Living room (TV)"}) {
        Notifying d(env, name);
        CHECK_EQ(TestClient::code_of(d.notify("Test notice.")), "OK");
        env.clock.advance(20'000);  // within the limit of codes on the screen
    }
    CHECK(env.toasts.size() == 4);
    CHECK(env.screen == (std::vector<std::string>{"NOVA: Test notice.", "NOVA: Test notice.", "NOVA: Test notice.", "NOVA (Living room (TV)): Test notice."}));
}

TEST(console_notify_counts_per_device_and_for_the_whole_console) {
    nht::Env env = notify_env();
    REQUIRE(env.rt != nullptr);
    auto a = std::make_unique<Notifying>(env);
    for (int i = 0; i < 3; ++i, env.clock.advance(1'000)) CHECK_EQ(TestClient::code_of(a->notify("a")), "OK");
    for (int i = 0; i < 30; ++i) CHECK_EQ(TestClient::code_of(a->notify("a")), "RATE_LIMITED");  // refused ones do not move the window
    CHECK_EQ(a->c.last["error"]["details"]["retry_after_ms"].get<int>(), 57'000);
    {  // a reconnection keeps the device's count
        TestClient again(env.bridge());
        REQUIRE(TestClient::code_of(again.login(a->cred)) == "OK");
        CHECK_EQ(TestClient::code_of(again.call("console.notify", {{"text", "a"}})), "RATE_LIMITED");
    }
    Notifying b(env);
    for (int i = 0; i < 3; ++i) CHECK_EQ(TestClient::code_of(b.notify("b")), "OK");
    CHECK_EQ(TestClient::code_of(b.notify("b")), "RATE_LIMITED");
    CHECK_EQ(b.c.last["error"]["details"]["retry_after_ms"].get<int>(), 60'000);  // its own limit, later than the console's
    // Revoked and paired again: a new device, the same console.
    CHECK_EQ(TestClient::code_of(a->c.call("auth.devices.revoke", {{"device_id", a->cred.device_id}})), "OK");
    a = std::make_unique<Notifying>(env);
    CHECK_EQ(TestClient::code_of(a->notify("a")), "RATE_LIMITED");
    CHECK_EQ(a->c.last["error"]["details"]["retry_after_ms"].get<int>(), 57'000);
    CHECK_EQ(env.screen.size(), 6u);
    env.clock.advance(56'999);
    CHECK_EQ(TestClient::code_of(a->notify("a")), "RATE_LIMITED");
    env.clock.advance(1);  // the first of the six leaves the window: one more, no burst
    CHECK_EQ(TestClient::code_of(a->notify("a")), "OK");
    CHECK_EQ(TestClient::code_of(a->notify("a")), "RATE_LIMITED");
}

TEST(console_notify_call_that_fails_or_hangs_leaves_the_bridge_alive) {
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    std::atomic<bool> hang{false};
    std::atomic<int> calls{0}, status{static_cast<int>(0x80020003u)};
    nht::Env env = notify_env();
    REQUIRE(env.rt != nullptr);
    env.notice_call = [&](const std::string&) {
        ++calls;
        if (hang) gate.wait();
        return status.load();
    };
    Notifying d(env);
    for (int i = 0; i < 5; ++i) CHECK_EQ(TestClient::code_of(d.notify("a")), "BACKEND_ERROR");  // refused by the console: not counted
    CHECK_EQ(calls.load(), 5);
    status = 0;
    hang = true;
    CHECK_EQ(TestClient::code_of(d.notify("a")), "BACKEND_ERROR");  // after 2 s, still in the console's call
    CHECK_EQ(TestClient::code_of(d.notify("a")), "RATE_LIMITED");   // one at a time: no second thread
    CHECK_EQ(calls.load(), 6);
    CHECK_EQ(TestClient::code_of(d.c.call("system.getStatus")), "OK");
    TestClient other(env.bridge(), "192.0.2.51");  // and a new pairing still gets its toast
    const auto toasts = env.toasts.size();
    CHECK(other.pair(env, "tv").has_value());
    CHECK_EQ(env.toasts.size(), toasts + 1);
    release.set_value();
    for (int i = 0; i < 500 && TestClient::code_of(d.notify("a")) != "OK"; ++i) {
        env.clock.advance(200);  // the 20 requests/s limit
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK_EQ(TestClient::code_of(d.c.last), "OK");  // the slot came back
}

// On a console the notice and the pairing code use the same call through two slots: one stuck leaves the other free.
TEST(a_stuck_notice_does_not_hold_back_the_pairing_toast) {
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    PairingToast notice([gate](const std::string&) { return gate.wait(), 0; });
    auto r = notice.show("n", std::chrono::milliseconds(20));
    CHECK(r.code() == OutcomeCode::BackendError);
    CHECK(notice.show("n").code() == OutcomeCode::Unavailable);
    auto outcome = std::make_shared<std::promise<std::string>>();
    PairingToast code([](const std::string&) { return 0; });
    CHECK(code.post("t", [] { return true; }, [outcome](const std::string& o) { outcome->set_value(o); }));
    CHECK_EQ(outcome->get_future().get(), "request returned 0x00000000");
    release.set_value();
}

// Draft 1.2 approval by on-screen code (§10.4): with features.screen_approval a privileged request gets its code on
// the screen only, and entering it grants the privileged scopes; otherwise nothing changes.
TEST(screen_approval_grants_privileged_scopes_only_through_the_screen) {
    {
        nht::Env env;  // off: the code goes to the output, privileged scopes are not granted
        REQUIRE(env.rt != nullptr);
        TestClient c(env.bridge());
        auto r = c.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "desktop"}, {"requested_scopes", {"ADMIN_OPERATIONS"}},
                                            {"client_nonce", P::generate_nonce()}});
        CHECK_EQ(r["result"]["code_shown_on"], "output");
        CHECK(env.screen.empty() && !env.last_code.empty());
    }
    Config::Features f;
    f.screen_approval = true;
    nht::Env env(nht::fixture_path(), -1, f);
    REQUIRE(env.rt != nullptr);
    TestClient c(env.bridge());
    auto cred = c.pair(env, "desktop", {"READ_SYSTEM", "ADMIN_OPERATIONS", "READ_KERNEL_LOG"});
    REQUIRE(cred.has_value());
    CHECK(env.last_code.empty());  // never on the output channel
    REQUIRE(env.screen.size() == 1);
    CHECK(env.screen[0].find("ADMIN_OPERATIONS, READ_KERNEL_LOG") != std::string::npos);
    CHECK(std::find(c.granted.begin(), c.granted.end(), "ADMIN_OPERATIONS") != c.granted.end());
    CHECK(std::find(c.granted.begin(), c.granted.end(), "READ_KERNEL_LOG") != c.granted.end());
    for (const auto& rec : env.rt->log().recent(0, 100000, LogLevel::Trace)) CHECK(rec.message.find(env.last_screen_code) == std::string::npos);
    // Without a privileged scope the output channel is used as before.
    TestClient d(env.bridge(), "192.0.2.51");
    auto r = d.call("auth.pair.begin", {{"client_name", "y"}, {"client_kind", "tv"}, {"requested_scopes", json::array()},
                                        {"client_nonce", P::generate_nonce()}});
    CHECK_EQ(r["result"]["code_shown_on"], "output");
    CHECK(!env.last_code.empty() && env.screen.size() == 1);
}

// Draft 1.2 §10.7: nobody reads the output any more (the payload loader's connection is closed).
TEST(closed_output_puts_the_code_on_the_screen_only) {
    for (bool approval : {false, true}) {
        Config::Features f;
        f.screen_approval = approval;
        nht::Env env(nht::fixture_path(), -1, f);
        REQUIRE(env.rt != nullptr);
        env.output_open = false;
        TestClient c(env.bridge());
        auto r = c.call("auth.pair.begin", {{"client_name", "OrbisLink TV"}, {"client_kind", "tv"}, {"client_nonce", std::string(32, 'a')},
                                            {"requested_scopes", {"READ_SYSTEM", "NOTIFY_CONSOLE", "ADMIN_OPERATIONS"}}});
        REQUIRE(TestClient::code_of(r) == "OK");
        CHECK_EQ(r["result"]["code_shown_on"], "screen");
        CHECK(env.toasts.empty());  // that toast repeats a code of the output
        REQUIRE(env.screen.size() == 1);
        // The privileged scope is named only where entering the code grants it.
        CHECK_EQ(env.screen[0], std::string(approval ? "approve ADMIN_OPERATIONS " : "") + "for 'OrbisLink TV': PAIRING CODE " + env.last_screen_code);
        const std::string pid = r["result"]["pairing_id"];
        auto complete = [&](const std::string& code) {
            return c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", P::pairing_proof(code, pid, std::string(32, 'a'))}});
        };
        if (!approval) {  // the output may have got part of the first code: it is not used again
            CHECK(!env.last_code.empty() && env.last_code != env.last_screen_code);
            CHECK_EQ(TestClient::code_of(complete(env.last_code)), "UNAUTHENTICATED");
        }
        r = complete(env.last_screen_code);
        REQUIRE(TestClient::code_of(r) == "OK");
        CHECK(P::ScopeSet::from_strings(r["result"]["granted_scopes"].get<std::vector<std::string>>()) ==
              (approval ? P::ScopeSet{P::Scope::ReadSystem, P::Scope::NotifyConsole, P::Scope::AdminOperations}
                        : P::ScopeSet{P::Scope::ReadSystem, P::Scope::NotifyConsole}));
        for (const auto& rec : env.rt->log().recent(0, 100000, LogLevel::Trace)) CHECK(rec.message.find(env.last_screen_code) == std::string::npos);
        for (const auto& m : c.conn->messages()) CHECK(m.dump().find("\"" + env.last_screen_code) == std::string::npos);
    }
}

TEST(closed_output_without_a_screen_refuses_to_pair) {
    nht::TempDir dir;
    host::HostOptions ho;
    ho.data_dir = dir.path;
    ho.on_pairing_code = [](const std::string&, const std::string&) { return false; };
    auto p = host::make_host_platform(ho);
    REQUIRE(p.is_ok());
    ManualClock clock;
    Logger log(Logger::Options{}, clock);
    bridge::AuthManager auth(dir.path + "/devices.json", *p.value().notifier, clock, log, {});
    auto r = auth.pair_begin(1, "192.0.2.10", "x", P::ClientKind::Tv, P::ScopeSet(), std::string(32, 'a'));
    CHECK(!r && r.error.code == P::ErrorCode::CapabilityUnavailable);
    CHECK(!auth.pairing_pending_on(1));
}

TEST(codes_on_the_screen_are_limited_per_address_and_for_the_console) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    env.output_open = false;
    auto from = [&](const std::string& remote) {
        TestClient c(env.bridge(), remote);  // a new connection each time, which also ends the pairing
        return begin(c, P::generate_nonce()), c.last;
    };
    {  // three mistypes, then a new code: never stopped
        TestClient c(env.bridge(), "192.0.2.10");
        const std::string pid = begin(c, P::generate_nonce());
        for (int i = 0; i < 3; ++i)
            CHECK_EQ(TestClient::code_of(c.call("auth.pair.complete", {{"pairing_id", pid}, {"proof", std::string(64, 'e')}})), "UNAUTHENTICATED");
        CHECK(c.pair(env, "tv").has_value());
    }
    env.clock.advance(1'000);
    CHECK_EQ(TestClient::code_of(from("192.0.2.10")), "OK");
    auto over = from("192.0.2.10");
    CHECK_EQ(TestClient::code_of(over), "RATE_LIMITED");
    CHECK_EQ(over["error"]["details"]["retry_after_ms"].get<int>(), 59'000);
    CHECK_EQ(env.screen.size(), 3u);
    const std::string last = env.last_code;
    for (const char* remote : {"192.0.2.11", "192.0.2.12", "192.0.2.13"}) CHECK_EQ(TestClient::code_of(from(remote)), "OK");
    CHECK_EQ(TestClient::code_of(from("192.0.2.14")), "RATE_LIMITED");  // the whole console's
    CHECK_EQ(env.screen.size(), 6u);
    env.clock.advance(58'999);
    CHECK_EQ(TestClient::code_of(from("192.0.2.14")), "RATE_LIMITED");  // refused ones do not move the window
    env.clock.advance(1);  // the first two leave it
    CHECK_EQ(TestClient::code_of(from("192.0.2.14")), "OK");
    CHECK_EQ(TestClient::code_of(from("192.0.2.10")), "OK");
    CHECK_EQ(TestClient::code_of(from("192.0.2.15")), "RATE_LIMITED");

    // While the output is open nobody is stopped; the toast that repeats its code is what the limit leaves out.
    env.output_open = true;
    for (int i = 0; i < 4; ++i) {
        auto r = from("192.0.2.16");
        CHECK_EQ(TestClient::code_of(r), "OK");
        CHECK_EQ(r["result"]["code_shown_on"], "output");
    }
    CHECK(env.toasts.empty());
    env.clock.advance(60'000);
    for (int i = 0; i < 4; ++i) CHECK_EQ(TestClient::code_of(from("192.0.2.16")), "OK");
    CHECK_EQ(env.toasts.size(), 3u);
}

TEST(approvals_by_code_count_towards_the_limit) {
    Config::Features f;
    f.screen_approval = true;
    nht::Env env(nht::fixture_path(), -1, f);
    REQUIRE(env.rt != nullptr);
    for (int i = 0; i < 4; ++i) {
        TestClient c(env.bridge());
        CHECK_EQ(c.pair(env, "desktop", {"ADMIN_OPERATIONS"}).has_value(), i < 3);
        if (i == 3) CHECK_EQ(TestClient::code_of(c.last), "RATE_LIMITED");
    }
    CHECK(env.last_code.empty() && env.screen.size() == 3);
}

// The console's call runs on its own thread: the answer waits for its status, the Bridge does not.
TEST(a_code_the_screen_does_not_take_drops_the_pairing) {
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    std::atomic<bool> hang{false};
    std::atomic<int> calls{0}, status{static_cast<int>(0x80020003u)};
    nht::Env env(nht::fixture_path(), -1, std::nullopt, nullptr, [&, gate](const std::string&) {
        ++calls;
        if (hang) gate.wait();
        return status.load();
    });
    REQUIRE(env.rt != nullptr);
    env.output_open = false;
    const json params = {{"client_name", "x"}, {"client_kind", "tv"}, {"client_nonce", std::string(32, 'a')}};
    TestClient a(env.bridge(), "192.0.2.10"), b(env.bridge(), "192.0.2.11");
    CHECK_EQ(TestClient::code_of(a.call_and_wait("auth.pair.begin", params)), "CAPABILITY_UNAVAILABLE");
    CHECK(!env.bridge().auth().pairing_pending_on(a.id));

    status = 0;
    hang = true;
    CHECK(a.call("auth.pair.begin", params)["id"] != "r-2");  // no answer yet
    for (int i = 0; i < 1000 && calls < 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    env.clock.advance(1'999);
    CHECK(env.bridge().tick(a.id));  // still awaited
    CHECK(a.response("r-2").is_null());
    CHECK_EQ(TestClient::code_of(b.call("system.getInfo")), "OK");  // others, and this connection, are served
    CHECK_EQ(TestClient::code_of(a.call("system.getInfo")), "OK");
    CHECK_EQ(TestClient::code_of(b.call("auth.pair.begin", params)), "CONFLICT");
    env.clock.advance(1);
    CHECK(!env.bridge().tick(a.id));
    CHECK_EQ(TestClient::code_of(a.response("r-2")), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(TestClient::code_of(b.call("auth.pair.begin", params)), "CAPABILITY_UNAVAILABLE");  // the call is still out: one at a time
    CHECK(!env.bridge().auth().pairing_pending_on(b.id));
    CHECK_EQ(calls.load(), 2);

    release.set_value();
    json r;
    for (int i = 0; i < 500 && TestClient::code_of(r = b.call_and_wait("auth.pair.begin", params)) != "OK"; ++i) {
        env.clock.advance(60'000);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK_EQ(TestClient::code_of(r), "OK");  // the slot came back
    CHECK_EQ(r["result"]["code_shown_on"], "screen");
}

TEST(a_pairing_whose_deadline_passes_before_the_screen_answers_is_dropped) {
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    nht::Env env(nht::fixture_path(), -1, std::nullopt, nullptr, [gate](const std::string&) { return gate.wait(), 0; });
    REQUIRE(env.rt != nullptr);
    env.output_open = false;
    TestClient a(env.bridge(), "192.0.2.10");
    a.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "tv"}, {"client_nonce", std::string(32, 'a')}}, 500);
    env.clock.advance(499);
    CHECK(env.bridge().tick(a.id));
    CHECK(env.bridge().auth().pairing_pending_on(a.id));
    env.clock.advance(1);
    CHECK(!env.bridge().tick(a.id));
    CHECK_EQ(TestClient::code_of(a.response("r-1")), "CAPABILITY_UNAVAILABLE");
    CHECK(!env.bridge().auth().pairing_pending_on(a.id));  // nobody waits 120 s for a pairing its app cannot finish
    release.set_value();
}

NHT_MAIN()
