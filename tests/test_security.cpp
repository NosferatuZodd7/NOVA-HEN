// SPDX-License-Identifier: GPL-3.0-or-later
// Security tests: unauthenticated access, bad proofs, expiry, revocation,
// scope denial, malformed/oversized messages, replay, rate limits, lockout.
#include "nova_hen_test.hpp"
#include "test_support.hpp"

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
    // A correctly signed request after expiry is answered SESSION_EXPIRED and not executed.
    const std::size_t jobs_before = env.rt->jobs().list().size();
    auto r = c.call("diagnostics.getReport");
    CHECK_EQ(r["error"]["code"], "SESSION_EXPIRED");
    CHECK_EQ(r["error"]["retryable"], false);
    CHECK_EQ(env.rt->jobs().list().size(), jobs_before);
    CHECK(!c.conn->closed);
    // No events after expiry, and the next message closes the connection.
    seen = c.conn->messages().size();
    env.rt->bus().publish(nova::hen::BusEvent{"job.started", {{"job_id", "j-x"}}});
    CHECK_EQ(c.conn->messages().size(), seen);
    c.call("auth.login", {{"device_id", cred->device_id}, {"client_nonce", P::generate_nonce()}, {"proof", std::string(64, '0')}});
    CHECK(c.conn->closed);
    CHECK_EQ(c.conn->close_code, 1008);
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
    CHECK_EQ(c.call("auth.devices.revoke", {{"device_id", cred->device_id}})["error"]["code"], "PERMISSION_DENIED");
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
    CHECK_EQ(c.call("auth.pair.begin", {{"client_name", "x"}, {"client_kind", "tv"}, {"requested_scopes", {"ROOT"}},
                                        {"client_nonce", P::generate_nonce()}})["error"]["code"], "INVALID_REQUEST");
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

NHT_MAIN()
