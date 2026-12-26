// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 remoteplay.* (nova-sdk PROTOCOL.md §10.8): who is signed in, one registration PIN at a time, and that
// neither a PIN nor an account id is anywhere but in the answer. Against a simulated console only.
#include <algorithm>
#include <atomic>
#include <chrono>

#include "nova_hen/common/fs.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace std::chrono_literals;
using nlohmann::json;
using nht::TestClient;
using Steady = std::chrono::steady_clock;

namespace {

constexpr std::uint64_t kAccount = 0x0807060504030201;
const char* const kAccountText = "AQIDBAUGBwg=";
const char* const kBegin = "remoteplay.register.begin";
const char* const kEnd = "remoteplay.register.end";

// A console whose calls can hang, be slow, fail and be counted.
struct FakeConsole final : nova::hen::IRemotePlayProvider {
    std::mutex mu;
    std::vector<std::string> calls;
    std::vector<nova::hen::ConsoleUser> signed_in{{0x10000001, "Player One", kAccount, true}, {0x10000002, "Guest", 0, false}, {0x10000003, "Quiet", std::nullopt, false}};
    std::atomic<int> users_status{0}, pin_status{0}, registered_status{0}, invalidate_status{0}, users_ms{0};
    std::atomic<std::uint32_t> next_pin{4711};
    std::optional<bool> registered = false;
    bool functions = true, registers = true;  // registers: false on a platform without the function (PS4)
    std::string hangs;  // the name of the call that hangs until `released`
    std::atomic<bool> released{false};

    void called(const std::string& name) {
        std::string stuck;
        {
            std::lock_guard<std::mutex> lk(mu);
            calls.push_back(name);
            stuck = hangs;
        }
        while (stuck == name && !released) std::this_thread::sleep_for(1ms);
    }
    int count(const std::string& name) {
        std::lock_guard<std::mutex> lk(mu);
        return static_cast<int>(std::count(calls.begin(), calls.end(), name));
    }
    bool reaches(const std::string& name, int n) {
        for (int i = 0; i < 400 && count(name) < n; ++i) std::this_thread::sleep_for(5ms);
        return count(name) == n;
    }
    std::vector<std::string> since(std::size_t from) {
        std::lock_guard<std::mutex> lk(mu);
        return {calls.begin() + static_cast<std::ptrdiff_t>(from), calls.end()};
    }

    void load() override { called("load"); }
    nova::hen::ProviderSupport users_support() const override { return {true, functions, {functions ? "fake" : "not found on this firmware"}}; }
    nova::hen::ProviderSupport register_support() const override {
        return registers ? users_support() : nova::hen::ProviderSupport{false, false, {"no Remote Play library"}};
    }
    int users(std::vector<nova::hen::ConsoleUser>& out) override {
        called("users");
        std::this_thread::sleep_for(std::chrono::milliseconds(users_ms));
        out = signed_in;
        return users_status;
    }
    int make_pin(std::uint32_t& pin) override {
        called("make_pin");
        pin = next_pin;
        return pin_status;
    }
    int device_registered(std::optional<bool>& out, std::string& codes) override {
        called("registered");
        out = registered;
        codes = "console status 3, reason 0x80FC1047";
        return registered_status;
    }
    int invalidate_pin() override {
        called("invalidate");
        return invalidate_status;
    }
};

struct World {
    std::shared_ptr<FakeConsole> console = std::make_shared<FakeConsole>();
    nht::Env env;
    explicit World(const std::function<void(FakeConsole&)>& prepare = {})
        : env(nht::fixture_path(), -1, features(), nullptr, nullptr, (prepare ? prepare(*console) : void(), console)) {
        env.approve = true;
    }
    static nova::hen::Config::Features features() {
        nova::hen::Config::Features f;
        f.remote_play = true;
        return f;
    }
    // A paired device with the scope, logged in on `c`.
    nht::Credentials join(TestClient& c, const std::string& name) {
        auto cr = TestClient(env.bridge()).pair(env, "desktop", {"READ_SYSTEM", "PAIR_REMOTE_PLAY"}, name);
        if (!cr) return {};
        c.login(*cr);
        return *cr;
    }
    json call(TestClient& c, const char* method) { return c.call_and_wait(method, json::object()); }
};

std::string code(const json& r) { return TestClient::code_of(r); }
json capability(TestClient& c, const std::string& id) {
    const json r = c.call("system.getCapabilities");
    for (auto& cap : r["result"]["capabilities"])
        if (cap["id"] == id) return cap;
    return {};
}

}  // namespace

TEST(off_by_default_with_the_reason) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    env.approve = true;
    TestClient c(env.bridge());
    auto cr = c.pair(env, "desktop", {"READ_SYSTEM", "PAIR_REMOTE_PLAY"});
    REQUIRE(cr.has_value());
    c.login(*cr);
    for (const char* id : {"remoteplay.users", "remoteplay.register"}) {
        const json cap = capability(c, id);
        CHECK(cap["supported"] == false && cap["available"] == false);
        CHECK(cap["version"] == "1.2" && cap["permission_required"] == "PAIR_REMOTE_PLAY");
        for (const char* option : {"features.remote_play", "features.screen_approval"}) CHECK(cap["limitations"].dump().find(option) != std::string::npos);
    }
    for (const char* m : {"remoteplay.users", kBegin, kEnd}) CHECK_EQ(code(c.call(m)), "CAPABILITY_UNSUPPORTED");
    CHECK(env.screen.empty());
}

TEST(a_platform_without_the_function_says_so_and_not_that_it_can_be_turned_on) {
    for (bool on : {false, true}) {
        auto console = std::make_shared<FakeConsole>();
        console->registers = false;
        nova::hen::Config::Features f;
        f.remote_play = on;
        nht::Env env(nht::fixture_path(), -1, f, nullptr, nullptr, console);
        TestClient c(env.bridge());
        auto cr = c.pair(env, "tv");
        REQUIRE(cr.has_value());
        c.login(*cr);
        const json cap = capability(c, "remoteplay.register");
        CHECK(cap["supported"] == false && cap["limitations"] == json({"no Remote Play library"}));
        CHECK_EQ(capability(c, "remoteplay.users")["supported"], on);
    }
}

TEST(on_without_the_approval_says_what_is_missing) {
    for (bool approval : {false, true}) {
        nova::hen::Config::Features f = World::features();
        f.screen_approval = approval;
        nht::Env env(nht::fixture_path(), -1, f);
        TestClient c(env.bridge());
        auto cr = c.pair(env, "tv");
        REQUIRE(cr.has_value());
        c.login(*cr);
        for (const char* id : {"remoteplay.users", "remoteplay.register"})
            CHECK_EQ(capability(c, id)["limitations"].dump().find("features.screen_approval is off") == std::string::npos, approval);
        const std::string log = nova::hen::read_file(env.dir.path + "/logs/nova.log").value();
        CHECK_EQ(log.find("features.screen_approval is off") == std::string::npos, approval);
    }
}

TEST(scope_only_with_the_users_approval) {
    World w;
    TestClient tv(w.env.bridge());
    auto cr = tv.pair(w.env, "tv");  // the kind's defaults
    REQUIRE(cr.has_value());
    CHECK(tv.granted.dump().find("PAIR_REMOTE_PLAY") == std::string::npos);
    tv.login(*cr);
    for (const char* m : {"remoteplay.users", kBegin, kEnd}) CHECK_EQ(code(tv.call(m)), "PERMISSION_DENIED");
    w.env.approve = false;
    TestClient refused(w.env.bridge());
    REQUIRE(refused.pair(w.env, "desktop", {"READ_SYSTEM", "PAIR_REMOTE_PLAY"}).has_value());
    CHECK(refused.granted.dump().find("PAIR_REMOTE_PLAY") == std::string::npos);

    nova::hen::Config::Features f = World::features();
    f.screen_approval = true;  // §10.4: the code on the screen says what entering it approves
    nht::Env env(nht::fixture_path(), -1, f);
    TestClient c(env.bridge());
    REQUIRE(c.pair(env, "desktop", {"PAIR_REMOTE_PLAY"}).has_value());
    CHECK(c.granted == json({"PAIR_REMOTE_PLAY"}));
    CHECK(env.screen.at(0).find("PAIR_REMOTE_PLAY") != std::string::npos);
}

TEST(simulated_console_of_the_fixture) {
    nht::Env env(nht::fixture_path(), -1, World::features());
    env.approve = true;
    TestClient c(env.bridge());
    auto cr = c.pair(env, "desktop", {"READ_SYSTEM", "PAIR_REMOTE_PLAY"});
    REQUIRE(cr.has_value());
    c.login(*cr);
    CHECK(capability(c, "remoteplay.register")["available"] == true);
    const json users = c.call_and_wait("remoteplay.users", json::object())["result"]["users"];
    REQUIRE(users.size() == 2);
    CHECK(users[0] == json({{"user_id", 268435457}, {"name", "Player One"}, {"account_id", kAccountText}, {"foreground", true}}));
    CHECK(users[1]["account_id"].is_null() && users[1]["foreground"] == false);
    const json pin = c.call_and_wait(kBegin, json::object());
    CHECK(pin["result"] == json({{"pin", "01234567"}, {"expires_in_s", 120}}));
    CHECK(c.call_and_wait(kEnd, json::object())["result"] == json({{"registered", false}}));
}

TEST(users_as_the_console_gives_them) {
    World w;
    TestClient c(w.env.bridge());
    w.join(c, "PC");
    json users = w.call(c, "remoteplay.users")["result"]["users"];
    REQUIRE(users.size() == 3);
    CHECK_EQ(users[0]["account_id"], kAccountText);
    CHECK(users[1].at("account_id").is_null());  // no account
    CHECK(!users[2].contains("account_id"));     // the console did not say
    {
        std::lock_guard<std::mutex> lk(w.console->mu);
        std::string accents;
        for (int i = 0; i < 70; ++i) accents += "\xC3\xA9";
        w.console->signed_in = {{1, "bad \xFF name", 1, false}, {2, std::string("a\x07") + "\xE2\x80\xAE" + "b", 1, false}, {3, accents, 1, false}};
    }
    users = w.call(c, "remoteplay.users")["result"]["users"];
    REQUIRE(users.size() == 3);
    CHECK(users[0]["name"] == "" && users[1]["name"] == "ab");
    CHECK_EQ(nova::protocol::utf8_length(users[2]["name"].get<std::string>()), 64u);
    CHECK_EQ(users[2]["account_id"], "AQAAAAAAAAA=");
    {
        std::lock_guard<std::mutex> lk(w.console->mu);
        w.console->signed_in.clear();
    }
    CHECK(w.call(c, "remoteplay.users")["result"] == json({{"users", json::array()}}));
    w.console->users_status = static_cast<int>(0x80960002);
    const json r = w.call(c, "remoteplay.users");
    CHECK_EQ(code(r), "BACKEND_ERROR");
    CHECK(r["error"]["details"] == json({{"console_code", "0x80960002"}}));
}

TEST(begin_shows_a_notice_and_only_end_asks_the_console) {
    World w;
    TestClient c(w.env.bridge());
    w.join(c, "PC");
    const auto from = w.console->since(0).size();
    CHECK_EQ(code(w.call(c, kEnd)), "NOT_FOUND");
    const json r = w.call(c, kBegin);
    CHECK(r["result"] == json({{"pin", "00004711"}, {"expires_in_s", 120}}));
    CHECK(w.env.screen == std::vector<std::string>{"NOVA (PC): Remote Play registration started"});
    for (int i = 0; i < 20; ++i) w.env.bridge().tick(c.id);
    CHECK(w.console->since(from) == std::vector<std::string>{"make_pin"});
    w.console->registered = true;
    CHECK(w.call(c, kEnd)["result"] == json({{"registered", true}}));
    CHECK(w.console->since(from) == (std::vector<std::string>{"make_pin", "registered"}));  // nothing to invalidate
    CHECK_EQ(code(w.call(c, kEnd)), "NOT_FOUND");
    w.console->registered.reset();  // an answer NOVA does not know
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    CHECK(w.call(c, kEnd)["result"]["registered"].is_null());
    CHECK_EQ(w.console->count("invalidate"), 1);
    w.console->registered_status = -1;
    w.console->registered = true;
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    CHECK(w.call(c, kEnd)["result"]["registered"].is_null());
    CHECK_EQ(w.console->count("invalidate"), 2);
}

TEST(one_pin_on_the_console) {
    World w;
    TestClient a(w.env.bridge()), a2(w.env.bridge()), b(w.env.bridge());
    const auto cr = w.join(a, "PC");
    a2.login(cr);
    w.join(b, "TV");
    CHECK_EQ(code(w.call(a, kBegin)), "OK");
    w.env.clock.advance(20'000);
    json r = w.call(b, kBegin);
    CHECK(code(r) == "CONFLICT" && r["error"]["details"] == json({{"retry_after_ms", 100'000}}));
    CHECK_EQ(code(w.call(b, kEnd)), "NOT_FOUND");
    CHECK_EQ(w.env.screen.size(), 1u);
    // The same device from another session: the old PIN goes before the new one is made, and the new session owns it.
    w.console->next_pin = 99'999'999;
    CHECK_EQ(w.call(a2, kBegin)["result"]["pin"], "99999999");
    const auto calls = w.console->since(0);
    CHECK(calls == (std::vector<std::string>{"load", "make_pin", "invalidate", "make_pin"}));
    w.env.bridge().on_close(a.id);
    CHECK_EQ(code(w.call(b, kBegin)), "CONFLICT");
    CHECK_EQ(code(w.call(a2, kEnd)), "OK");
    CHECK_EQ(code(w.call(b, kBegin)), "OK");
}

TEST(rate_limits_outlive_a_connection_and_leave_the_old_pin) {
    World w;
    std::vector<std::unique_ptr<TestClient>> c;
    std::vector<nht::Credentials> cr;
    for (const char* name : {"one", "two", "three"}) {
        c.push_back(std::make_unique<TestClient>(w.env.bridge()));
        cr.push_back(w.join(*c.back(), name));
    }
    for (int i = 0; i < 2; ++i) CHECK_EQ(code(w.call(*c[0], kBegin)), "OK");
    c[0] = std::make_unique<TestClient>(w.env.bridge());
    c[0]->login(cr[0]);
    w.env.clock.advance(1000);
    CHECK_EQ(code(w.call(*c[0], kBegin)), "OK");
    json r = w.call(*c[0], kBegin);
    CHECK(code(r) == "RATE_LIMITED" && r["error"]["details"]["retry_after_ms"] == 59'000);
    CHECK_EQ(w.env.screen.size(), 3u);
    CHECK_EQ(code(w.call(*c[0], kEnd)), "OK");  // still alive
    w.console->pin_status = -1;                  // counted whatever the console answers
    for (int i = 0; i < 3; ++i) CHECK_EQ(code(w.call(*c[1], kBegin)), "BACKEND_ERROR");
    CHECK_EQ(code(w.call(*c[2], kBegin)), "RATE_LIMITED");  // 6 on this console
    w.env.clock.advance(60'000);
    w.console->pin_status = 0;
    CHECK_EQ(code(w.call(*c[2], kBegin)), "OK");
}

TEST(the_console_refuses) {
    World w([](FakeConsole& k) { k.pin_status = static_cast<int>(0x80FC0001); });
    TestClient a(w.env.bridge()), b(w.env.bridge());
    w.join(a, "PC");
    w.join(b, "TV");
    const json r = w.call(a, kBegin);
    CHECK(code(r) == "BACKEND_ERROR" && r["error"]["details"] == json({{"console_code", "0x80FC0001"}}));
    CHECK_EQ(code(w.call(a, kEnd)), "NOT_FOUND");
    w.console->pin_status = 0;
    w.console->next_pin = 100'000'000;  // not 8 digits: told to forget it
    CHECK_EQ(code(w.call(b, kBegin)), "CAPABILITY_UNAVAILABLE");
    CHECK(w.console->reaches("invalidate", 1));
}

TEST(functions_not_found) {
    World w([](FakeConsole& k) { k.functions = false; });
    TestClient c(w.env.bridge());
    w.join(c, "PC");
    const json cap = capability(c, "remoteplay.register");
    CHECK(cap["supported"] == true && cap["available"] == false && cap["limitations"].dump().find("not found") != std::string::npos);
    for (const char* m : {"remoteplay.users", kBegin, kEnd}) CHECK_EQ(code(w.call(c, m)), "CAPABILITY_UNAVAILABLE");
}

TEST(no_notice_no_pin) {
    World w;
    TestClient c(w.env.bridge());
    w.join(c, "PC");
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    w.env.notice_call = [](const std::string&) { return -1; };
    CHECK_EQ(code(w.call(c, kBegin)), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(w.console->count("make_pin"), 1);
    CHECK(w.console->reaches("invalidate", 1));  // the old one is gone too
    CHECK_EQ(code(w.call(c, kEnd)), "NOT_FOUND");
    auto released = std::make_shared<std::atomic<bool>>(false);
    w.env.notice_call = [released](const std::string&) {
        while (!*released) std::this_thread::sleep_for(1ms);
        return 0;
    };
    const auto t0 = Steady::now();
    CHECK_EQ(code(w.call(c, kBegin)), "CAPABILITY_UNAVAILABLE");
    CHECK(Steady::now() - t0 < 4s);
    CHECK_EQ(w.console->count("make_pin"), 1);
    const int threads = nht::threads_now();
    *released = true;
    CHECK(nht::threads_settle_at(threads - 1));  // the notice's own, that still uses `w`
}

TEST(a_pin_ends_with_its_session_time_and_device) {
    World w;
    auto a = std::make_unique<TestClient>(w.env.bridge());
    const auto cr = w.join(*a, "PC");
    TestClient b(w.env.bridge());
    w.join(b, "TV");
    CHECK_EQ(code(w.call(*a, kBegin)), "OK");
    a.reset();  // the connection drops with a PIN alive
    CHECK(w.console->reaches("invalidate", 1));

    a = std::make_unique<TestClient>(w.env.bridge());
    a->login(cr);
    CHECK_EQ(code(w.call(*a, kEnd)), "NOT_FOUND");  // coming back does not bring it back
    CHECK_EQ(code(w.call(*a, kBegin)), "OK");
    w.env.clock.advance(119'999);
    w.env.bridge().tick(a->id);
    std::this_thread::sleep_for(20ms);
    CHECK_EQ(w.console->count("invalidate"), 1);
    w.env.clock.advance(1);
    w.env.bridge().tick(b.id);  // any connection's
    CHECK(w.console->reaches("invalidate", 2));
    CHECK_EQ(code(w.call(*a, kEnd)), "NOT_FOUND");

    CHECK_EQ(code(w.call(*a, kBegin)), "OK");
    CHECK_EQ(code(a->call("auth.devices.revoke", {{"device_id", cr.device_id}})), "OK");
    CHECK(a->conn->closed);
    CHECK(w.console->reaches("invalidate", 3));

    CHECK_EQ(code(w.call(b, kBegin)), "OK");
    b.seq = 0;  // a replayed message ends the session
    CHECK_EQ(code(b.call("system.getStatus")), "REPLAY_DETECTED");
    CHECK(w.console->reaches("invalidate", 4));
    CHECK_EQ(w.console->count("registered"), 0);
}

TEST(a_pin_ends_when_its_session_expires) {
    World w;
    TestClient c(w.env.bridge());
    w.env.bridge().auth().set_session_ttl_ms(10'000);
    w.join(c, "PC");
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    w.env.clock.advance(10'000);
    w.env.bridge().tick(c.id);
    CHECK(w.console->reaches("invalidate", 1));
}

TEST(a_pin_ends_when_nova_stops) {
    World w;
    TestClient c(w.env.bridge());
    const auto cr = w.join(c, "PC");
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    w.env.rt->stop();
    CHECK_EQ(w.console->count("invalidate"), 1);  // told before stop() returned
    TestClient late(w.env.bridge());
    late.login(cr);
    for (const char* m : {"remoteplay.users", kBegin}) CHECK_EQ(code(w.call(late, m)), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(w.console->count("make_pin"), 1);
}

// Slow calls, none of which hangs: ending a PIN waits for the one that is running and no other.
TEST(a_flood_of_users_calls_holds_back_no_invalidation) {
    World w;
    TestClient flooder(w.env.bridge()), c(w.env.bridge());
    w.join(flooder, "flooder");
    w.join(c, "PC");
    const auto flood = [&] {
        for (int i = 0; i < 30; ++i) flooder.call("remoteplay.users");
    };
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    w.console->users_ms = 400;
    flood();
    auto t0 = Steady::now();
    CHECK(w.call(c, kEnd)["result"] == json({{"registered", false}}));
    CHECK(Steady::now() - t0 < 1s);
    CHECK_EQ(w.console->count("invalidate"), 1);
    // All 30 have their answer, from two calls of the console.
    int answered = 0;
    for (int i = 0; i < 300 && answered < 30; ++i) {
        std::this_thread::sleep_for(10ms);
        w.env.bridge().tick(flooder.id);
        answered = 0;
        for (auto& m : flooder.conn->messages()) answered += m.contains("result") && m["result"].contains("users");
    }
    CHECK_EQ(answered, 30);
    CHECK_EQ(w.console->count("users"), 2);

    w.env.clock.advance(61'000);
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    w.console->users_ms = 1800;  // two of them would be more than stop() waits
    flood();
    CHECK(w.console->reaches("users", 3));
    t0 = Steady::now();
    w.env.rt->stop();
    CHECK(Steady::now() - t0 < 2500ms);
    CHECK_EQ(w.console->count("invalidate"), 2);
    CHECK_EQ(w.console->count("users"), 3);  // the one that waited is not made any more
}

TEST(an_invalidation_the_console_refuses_is_tried_again_at_stop) {
    for (bool refuses : {true, false}) {
        World w;
        TestClient c(w.env.bridge());
        w.join(c, "PC");
        CHECK_EQ(code(w.call(c, kBegin)), "OK");
        w.console->invalidate_status = refuses ? static_cast<int>(0x80FC0001) : 0;
        CHECK(w.call(c, kEnd)["result"] == json({{"registered", false}}));
        w.env.rt->stop();
        CHECK_EQ(w.console->count("invalidate"), refuses ? 2 : 1);
    }
}

TEST(a_call_that_hangs_holds_nothing_else) {
    World w([](FakeConsole& k) { k.hangs = "make_pin"; });
    TestClient a(w.env.bridge()), b(w.env.bridge());
    w.join(a, "PC");
    w.join(b, "TV");
    auto t0 = Steady::now();
    a.call(kBegin);
    CHECK_EQ(code(a.call("system.getStatus")), "OK");
    CHECK_EQ(code(b.call("system.getStatus")), "OK");
    CHECK_EQ(code(b.call(kBegin)), "CONFLICT");  // it is being made
    CHECK(Steady::now() - t0 < 1s);
    // The third request of `a` was its status: the answer to begin, its second one, comes from a tick.
    json r;
    for (int i = 0; i < 500 && r.is_null(); ++i) {
        std::this_thread::sleep_for(10ms);
        w.env.bridge().tick(a.id);
        for (auto& m : a.conn->messages())
            if (m.value("status", "") == "error" && m["error"]["code"] == "CAPABILITY_UNAVAILABLE") r = m;
    }
    CHECK(!r.is_null());
    CHECK(Steady::now() - t0 >= 2900ms && Steady::now() - t0 < 5s);
    // The console is still at it: nothing else is tried, and that is said at once.
    t0 = Steady::now();
    CHECK_EQ(code(w.call(b, "remoteplay.users")), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(code(w.call(b, kBegin)), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(code(w.call(a, kEnd)), "CAPABILITY_UNAVAILABLE");
    for (const char* id : {"remoteplay.users", "remoteplay.register"}) {
        const json cap = capability(b, id);
        CHECK(cap["supported"] == true && cap["available"] == false && cap["limitations"].dump().find("has not answered") != std::string::npos);
    }
    CHECK(Steady::now() - t0 < 1s);
    CHECK(w.env.screen.size() == 1);  // no notice for a PIN that cannot be made
    CHECK_EQ(w.console->count("invalidate"), 0);
    // It makes one after all: forgotten at once, for nobody.
    w.console->released = true;
    CHECK(w.console->reaches("invalidate", 1));
    for (int i = 0; i < 100 && code(w.call(b, "remoteplay.users")) != "OK"; ++i) std::this_thread::sleep_for(5ms);
    CHECK_EQ(code(w.call(b, "remoteplay.users")), "OK");
    CHECK(capability(b, "remoteplay.register")["available"] == true);
    CHECK_EQ(code(w.call(b, kBegin)), "OK");
    for (auto& m : a.conn->messages()) CHECK(m.dump().find("00004711") == std::string::npos);
}

TEST(end_gives_up_a_pin_also_while_the_console_does_not_answer) {
    World w([](FakeConsole& k) { k.hangs = "users"; });
    TestClient a(w.env.bridge()), b(w.env.bridge());
    w.join(a, "PC");
    w.join(b, "TV");
    CHECK_EQ(code(w.call(a, kBegin)), "OK");
    CHECK_EQ(code(w.call(b, "remoteplay.users")), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(code(w.call(a, kEnd)), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(w.console->count("invalidate"), 0);
    w.console->released = true;
    CHECK(w.console->reaches("invalidate", 1));
}

TEST(a_session_that_drops_while_its_pin_is_made) {
    World w([](FakeConsole& k) { k.hangs = "make_pin"; });
    {
        TestClient a(w.env.bridge());
        w.join(a, "PC");
        a.call(kBegin);
        CHECK(w.console->reaches("make_pin", 1));
    }
    w.console->released = true;
    CHECK(w.console->reaches("invalidate", 1));
}

TEST(a_begin_past_its_deadline_can_be_ended) {
    World w([](FakeConsole& k) { k.hangs = "make_pin"; });
    TestClient c(w.env.bridge());
    w.join(c, "PC");
    c.call(kBegin, json::object(), 100);
    w.env.clock.advance(200);
    w.env.bridge().tick(c.id);
    CHECK(c.conn->messages().back()["error"]["code"] == "DEADLINE_EXCEEDED");
    w.console->released = true;
    CHECK(w.console->reaches("make_pin", 1));
    CHECK_EQ(code(w.call(c, kEnd)), "OK");
    CHECK_EQ(w.console->count("invalidate"), 1);
}

TEST(hanging_at_load_or_end_stops_neither_start_nor_stop) {
    for (const char* name : {"load", "registered", "invalidate"}) {
        auto t0 = Steady::now();
        auto w = std::make_unique<World>([&](FakeConsole& k) { k.hangs = name; });
        CHECK(Steady::now() - t0 < 5s);
        REQUIRE(w->env.rt != nullptr);
        auto console = w->console;
        {
            TestClient c(w->env.bridge());
            w->join(c, "PC");
            if (std::string(name) == "load") {
                CHECK(capability(c, "remoteplay.users")["available"] == false);
                CHECK_EQ(code(w->call(c, "remoteplay.users")), "CAPABILITY_UNAVAILABLE");
            } else {
                CHECK_EQ(code(w->call(c, kBegin)), "OK");
                CHECK_EQ(code(w->call(c, kEnd)), "CAPABILITY_UNAVAILABLE");
            }
        }
        t0 = Steady::now();
        w.reset();
        CHECK(Steady::now() - t0 < 5s);
        console->released = true;  // the thread it left behind ends by itself, with NOVA gone
        CHECK(console->reaches("invalidate", std::string(name) == "load" ? 0 : 1));
        std::weak_ptr<FakeConsole> left = console;
        console.reset();
        for (int i = 0; i < 400 && !left.expired(); ++i) std::this_thread::sleep_for(5ms);
        CHECK(left.expired());
    }
}

TEST(neither_pin_nor_account_is_anywhere_else) {
    World w;
    TestClient watcher(w.env.bridge());
    auto cr = watcher.pair(w.env, "desktop", {"READ_SYSTEM", "READ_DIAGNOSTICS", "MANAGE_JOBS"});
    REQUIRE(cr.has_value());
    watcher.login(*cr);
    CHECK_EQ(code(watcher.call("events.subscribe", {{"events", {"*"}}})), "OK");
    TestClient c(w.env.bridge());
    w.join(c, "PC");
    w.console->next_pin = 73519264;
    CHECK_EQ(code(w.call(c, "remoteplay.users")), "OK");
    CHECK_EQ(w.call(c, kBegin)["result"]["pin"], "73519264");
    TestClient other(w.env.bridge());
    w.join(other, "TV");
    std::string errors = w.call(other, kBegin).dump();
    CHECK_EQ(code(w.call(c, kBegin)), "OK");
    CHECK_EQ(code(w.call(c, kEnd)), "OK");
    errors += w.call(c, kEnd).dump();
    w.console->pin_status = -1;
    errors += w.call(c, kBegin).dump();
    CHECK_EQ(code(watcher.call("diagnostics.getReport")), "OK");
    for (int i = 0; i < 200 && watcher.events("job.completed").empty(); ++i) std::this_thread::sleep_for(10ms);
    w.env.bridge().tick(c.id);  // writes the last lines to the log
    const std::string logs = watcher.call("diagnostics.getLogs", {{"limit", 200}}).dump();
    CHECK(logs.find("registration PIN given to ") != std::string::npos);
    CHECK(logs.find("registration ended: registered no, console status 3, reason 0x80FC1047") != std::string::npos);
    std::string all = errors + logs + nova::hen::read_file(w.env.dir.path + "/logs/nova.log").value();
    for (auto& m : watcher.conn->messages()) all += m.dump();
    for (auto& s : w.env.screen) all += s;
    for (auto& f : std::filesystem::recursive_directory_iterator(w.env.dir.path))
        if (f.is_regular_file()) all += nova::hen::read_file(f.path().string()).value();
    CHECK(!watcher.events("job.completed").empty());
    for (const char* secret : {"73519264", kAccountText, "578437695752307201", "0807060504030201", "Player One"})
        CHECK(all.find(secret) == std::string::npos);
}

NHT_MAIN()
