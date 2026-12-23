// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 storage.getSpace (nova-sdk PROTOCOL.md §10.6): name to place, statfs() numbers to the answer, one read at
// a time, a drive that never answers, and the method through the Bridge with the feature off and on.
#include <atomic>
#include <cerrno>
#include <limits>
#include <thread>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/services/disk_space.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nht::TestClient;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {

std::string code(const json& r) { return TestClient::code_of(r); }

// Answers for `place` itself; the call for `stuck` blocks until release().
struct Disks : IDisksProvider {
    std::string stuck;
    bool throws = false;
    std::atomic<bool> released{false};
    mutable std::atomic<int> running{0}, most{0}, calls{0};
    ProviderSupport support() const override { return {true, true, {}}; }
    int stat_place(const std::string& place, DiskStat& out) const override {
        ++calls;
        const int now = ++running;
        if (now > most) most = now;
        while (place == stuck && !released) std::this_thread::sleep_for(1ms);
        std::this_thread::sleep_for(2ms);
        --running;
        if (throws) throw std::runtime_error("provider bug");
        out = {place, 512, 100, 50};
        return 0;
    }
};

}  // namespace

TEST(disk_names_map_to_fixed_places) {
    CHECK_EQ(disk_place("internal"), "/user");
    CHECK_EQ(disk_place("external"), "/mnt/ext0");
    CHECK_EQ(disk_place("usb0"), "/mnt/usb0");
    CHECK_EQ(disk_place("usb7"), "/mnt/usb7");
    for (const char* bad : {"", "/user", "usb8", "usb", "../user", "USB0", "ext0"}) CHECK_EQ(disk_place(bad), "");
}

TEST(disk_space_from_statfs_numbers) {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::uint64_t kHuge = std::numeric_limits<std::uint64_t>::max();
    struct Row {
        const char* what;
        int err;
        DiskStat s;
        const char* want;  // "ok", "absent" or "error"
        std::uint64_t free, total;
    };
    const std::string at = "/mnt/usb0";
    const Row rows[] = {
        {"mounted", 0, {at, 4096, 1000, 250}, "ok", 1024000, 4096000},
        {"nothing mounted: the root file system answers", 0, {"/", 4096, 1000, 250}, "absent", 0, 0},
        {"nothing mounted: the parent directory's answers", 0, {"/mnt", 4096, 1000, 250}, "absent", 0, 0},
        {"another drive answers", 0, {"/mnt/usb1", 4096, 1000, 250}, "absent", 0, 0},
        {"a place that starts the same", 0, {"/mnt/usb01", 4096, 1000, 250}, "absent", 0, 0},
        {"no name", 0, {"", 4096, 1000, 250}, "absent", 0, 0},
        {"no such place", ENOENT, {}, "absent", 0, 0},
        {"statfs fails", EIO, {}, "error", 0, 0},
        {"statfs refused", EACCES, {at, 4096, 1000, 250}, "error", 0, 0},
        {"full", 0, {at, 4096, 1000, 0}, "ok", 0, 4096000},
        {"the reserve is in use", 0, {at, 4096, 1000, -20}, "ok", 0, 4096000},
        {"the smallest negative", 0, {at, 4096, 1000, std::numeric_limits<std::int64_t>::min()}, "ok", 0, 4096000},
        {"empty", 0, {at, 4096, 1000, 1000}, "ok", 4096000, 4096000},
        {"block size 0", 0, {at, 0, 1000, 250}, "error", 0, 0},
        {"no blocks", 0, {at, 4096, 0, 0}, "error", 0, 0},
        {"free over total", 0, {at, 4096, 1000, 1001}, "error", 0, 0},
        {"over 2 TB in 512-byte blocks", 0, {at, 512, 5860533168, 4294967297}, "ok", 2199023256064, 3000592982016},
        {"over 16 TB in 4 KiB blocks", 0, {at, 4096, 4882812500, 4394531250}, "ok", 18000000000000, 20000000000000},
        {"2^63 - 1 bytes", 0, {at, 1, static_cast<std::uint64_t>(kMax), kMax}, "ok", static_cast<std::uint64_t>(kMax), static_cast<std::uint64_t>(kMax)},
        {"2^63 bytes", 0, {at, 4096, 1ull << 51, 1}, "error", 0, 0},
        {"2^64 bytes and a little: wraps to a small number", 0, {at, 4096, (1ull << 52) + 1, 1}, "error", 0, 0},
        {"every bit set", 0, {at, kHuge, kHuge, kMax}, "error", 0, 0},
    };
    for (const auto& r : rows) {
        const auto out = disk_space_result("usb0", at, r.err, r.s);
        const std::string want = r.want;
        bool good = false;
        if (want == "error") good = out.code() == OutcomeCode::Unavailable;
        else if (want == "absent") good = out && out.value() == json({{"disk", "usb0"}, {"available", false}});
        else good = out && out.value() == json({{"disk", "usb0"}, {"available", true}, {"free_bytes", r.free}, {"total_bytes", r.total}});
        if (!good) std::fprintf(stderr, "  row: %s\n", r.what);
        CHECK(good);
    }
}

TEST(disk_reads_go_one_at_a_time_and_a_stuck_drive_holds_nobody) {
    SystemClock clock;
    Logger log({}, clock);
    auto disks = std::make_shared<Disks>();
    {
        DiskSpaceService s(disks, true, log);
        std::vector<std::thread> all;
        std::atomic<int> ok{0};
        for (int i = 0; i < 8; ++i) all.emplace_back([&, i] { ok += s.space("usb" + std::to_string(i)).is_ok(); });
        for (auto& t : all) t.join();
        CHECK_EQ(ok.load(), 8);
        CHECK_EQ(disks->most.load(), 1);
        disks->throws = true;  // a provider that throws does not end the process
        CHECK(s.space("usb0").code() == OutcomeCode::Unavailable);
        disks->throws = false;
        CHECK(s.space("usb0").is_ok());
    }
    disks->stuck = "/mnt/usb3";
    {
        DiskSpaceService s(disks, true, log, 100ms);
        CHECK(s.space("usb3").code() == OutcomeCode::Unavailable);  // returns although the call does not
        const int before = disks->calls;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) CHECK(s.space("internal").code() == OutcomeCode::Unavailable);
        CHECK(std::chrono::steady_clock::now() - t0 < 1500ms);  // known to be stuck: refused at once, not after 100 ms each
        CHECK_EQ(disks->calls.load(), before);                 // and no threads pile up
        disks->released = true;
        bool back = false;
        for (int i = 0; i < 200 && !back; ++i) {
            std::this_thread::sleep_for(10ms);
            back = s.space("internal").is_ok();
        }
        CHECK(back);
        disks->released = false;
        CHECK(s.space("usb3").code() == OutcomeCode::Unavailable);
    }  // the service goes first, the stuck call later
    disks->released = true;
    for (int i = 0; i < 500 && disks->running; ++i) std::this_thread::sleep_for(10ms);
    CHECK_EQ(disks->running.load(), 0);
}

TEST(disk_space_is_off_by_default) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    CHECK(!Config{}.features.disk_space);
    TestClient c(env.bridge());
    CHECK_EQ(code(c.call("storage.getSpace", {{"disk", "internal"}})), "UNAUTHENTICATED");
    auto cred = c.pair(env, "desktop");
    REQUIRE(cred.has_value() && code(c.login(*cred)) == "OK");
    for (const char* disk : {"internal", "/user"})
        CHECK_EQ(code(c.call("storage.getSpace", {{"disk", disk}})), "CAPABILITY_UNSUPPORTED");
    bool seen = false;
    const json caps = c.call("system.getCapabilities")["result"]["capabilities"];
    for (const auto& cap : caps)
        if (cap["id"] == "storage.space") {
            seen = true;
            CHECK_EQ(cap["supported"], false);
            CHECK_EQ(cap["permission_required"], "READ_TELEMETRY");
            CHECK(cap["limitations"][0].get<std::string>().find("features.disk_space") != std::string::npos);
        }
    CHECK(seen);
}

TEST(disk_space_through_the_bridge) {
    Config::Features f;
    f.disk_space = true;
    nht::Env env(nht::fixture_path(), -1, f);
    REQUIRE(env.rt != nullptr);
    {  // Before login, and without the scope.
        TestClient c(env.bridge());
        CHECK_EQ(code(c.call("storage.getSpace", {{"disk", "internal"}})), "UNAUTHENTICATED");
        auto cred = c.pair(env, "desktop", {"READ_SYSTEM"});
        REQUIRE(cred.has_value() && code(c.login(*cred)) == "OK");
        CHECK_EQ(code(c.call("storage.getSpace", {{"disk", "internal"}})), "PERMISSION_DENIED");
    }
    TestClient c(env.bridge());
    auto cred = c.pair(env, "tv");  // the default scopes
    REQUIRE(cred.has_value() && code(c.login(*cred)) == "OK");
    auto ask = [&](json disk) { return c.call("storage.getSpace", {{"disk", std::move(disk)}}); };
    CHECK(ask("internal")["result"] == json({{"disk", "internal"}, {"available", true}, {"free_bytes", 123456786432}, {"total_bytes", 987646320640}}));
    CHECK(ask("external")["result"] == json({{"disk", "external"}, {"available", true}, {"free_bytes", 0}, {"total_bytes", 20000114933760}}));
    CHECK(ask("usb0")["result"]["free_bytes"] == 1048576);
    CHECK_EQ(code(ask("usb1")), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(ask("usb1")["error"]["retryable"], true);
    for (int i = 2; i < 8; ++i) {
        const std::string usb = "usb" + std::to_string(i);
        CHECK(ask(usb)["result"] == json({{"disk", usb}, {"available", false}}));
    }
    CHECK_EQ(code(c.call("storage.getSpace")), "INVALID_REQUEST");
    env.clock.advance(5000);  // the request rate limit
    for (const json& bad : {json("/user"), json("/mnt/usb0"), json("../usb0"), json("usb8"), json("USB0"), json(""), json("internal "),
                            json(std::string("usb0\0", 5)), json("some-very-long-secret-name"), json(0), json(nullptr), json::array({"usb0"})}) {
        auto r = ask(bad);
        CHECK_EQ(code(r), "INVALID_REQUEST");
        if (bad.is_string() && bad.get<std::string>().size() > 5) CHECK(r.dump().find(bad.get<std::string>()) == std::string::npos);
    }
    CHECK_EQ(code(c.call("system.getStatus")), "OK");
}

// A config from before the feature, or with a wrong type for it, leaves it off; what NOVA writes keeps it.
TEST(disk_space_config) {
    CHECK(!parse_config({{"schema_version", 2}, {"features", {{"files", true}}}}).config.features.disk_space);
    CHECK(parse_config({{"schema_version", 2}, {"features", {{"disk_space", true}}}}).config.features.disk_space);
    auto wrong = parse_config({{"schema_version", 2}, {"features", {{"disk_space", 1}}}});
    CHECK(!wrong.config.features.disk_space && !wrong.warnings.empty());
    Config c;
    c.features.disk_space = true;
    CHECK(parse_config_strict(config_to_json(c)).value().features.disk_space);
    auto text = read_file(std::string(NOVA_HEN_SOURCE_DIR) + "/configs/nova-config.example.json");
    REQUIRE(text.is_ok());
    CHECK(json::parse(text.value()) == config_to_json(Config{}));
}

NHT_MAIN()
