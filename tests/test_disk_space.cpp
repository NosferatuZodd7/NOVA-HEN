// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 storage.getSpace (nova-sdk PROTOCOL.md §10.6): name to place, statfs() numbers to the answer, a drive
// that never answers, and the method through the Bridge with the feature off and on.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <sstream>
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

// Answers for `place` itself; the calls for the `stuck` places do not return before release().
struct Disks : IDisksProvider {
    explicit Disks(std::vector<std::string> stuck_places = {}) : stuck(std::move(stuck_places)) {}
    const std::vector<std::string> stuck;
    std::atomic<bool> throws{false}, released{false};
    mutable std::atomic<int> running{0}, calls{0};
    ProviderSupport support() const override { return {true, true, {}}; }
    int stat_place(const std::string& place, DiskStat& out) const override {
        ++calls;
        ++running;
        while (!released && std::find(stuck.begin(), stuck.end(), place) != stuck.end()) std::this_thread::sleep_for(1ms);
        if (!throws) out = {place, 512, 100, 50};
        --running;
        if (throws) throw std::runtime_error("provider bug");
        return 0;
    }
    bool idle_soon() const {
        for (int i = 0; i < 500 && running; ++i) std::this_thread::sleep_for(10ms);
        return running == 0;
    }
};

Outcome<Json> wait_for(const DiskSpaceService& s, const DiskSpaceService::Request& r) {
    for (;; std::this_thread::sleep_for(1ms))
        if (auto a = s.poll(r)) return *a;
}

int threads_now() {
    int n = 0;
    for ([[maybe_unused]] const auto& e : std::filesystem::directory_iterator("/proc/self/task")) ++n;
    return n;
}

// A read that has answered may still be ending its thread.
bool threads_settle_at(int n) {
    for (int i = 0; i < 200 && threads_now() != n; ++i) std::this_thread::sleep_for(5ms);
    return threads_now() == n;
}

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
        {"a part of the path is not a folder", ENOTDIR, {}, "error", 0, 0},
        {"the drive was pulled out", ENXIO, {}, "error", 0, 0},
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
    for (const auto& r : rows)
        for (const std::string disk : {"usb0", "external", "internal"}) {
            DiskStat stat = r.s;
            if (stat.mounted_on == at) stat.mounted_on = disk_place(disk);
            const auto out = disk_space_result(disk, disk_place(disk), r.err, stat);
            const std::string want = r.want;
            bool good = false;
            if (want == "error" || (want == "absent" && disk == "internal")) good = out.code() == OutcomeCode::Unavailable;
            else if (want == "absent") good = out && out.value() == json({{"disk", disk}, {"available", false}});
            else good = out && out.value() == json({{"disk", disk}, {"available", true}, {"free_bytes", r.free}, {"total_bytes", r.total}});
            if (!good) std::fprintf(stderr, "  row: %s, %s\n", r.what, disk.c_str());
            CHECK(good);
        }
}

// Every read of free space on a console goes through disk_bytes(): the platform files cannot be built here, so this
// reads them. f_bavail is signed; cast to uint64 unchecked, a negative one was a huge number.
TEST(console_platforms_have_one_free_space_calculation) {
    for (const char* ps : {"ps4", "ps5"}) {
        std::string text;
        for (const auto& e : std::filesystem::recursive_directory_iterator(std::string(NOVA_HEN_SOURCE_DIR) + "/source/platform/" + ps))
            if (e.is_regular_file()) text += read_file(e.path().string()).value();
        std::istringstream in(text);
        int calls = 0, readers = 0, functions = 0, converted = 0;
        for (std::string line; std::getline(in, line);) {
            line = line.substr(0, line.find("//"));
            auto has = [&](const char* word) { return line.find(word) != std::string::npos; };
            calls += has("statfs(");
            const bool numbers = has("f_bavail") || has("f_bfree") || has("f_blocks") || has("f_bsize") || has("f_frsize");
            readers += numbers;
            if (numbers) CHECK(has("out = {") && has("s.f_bsize, s.f_blocks, s.f_bavail};"));  // as the system gave them
            CHECK(!has("statvfs") && !has("available_blocks") && !has("block_size") && !has("filesystem"));
            functions += has("free_bytes(");
            converted += has("= place_bytes(");
        }
        CHECK_EQ(calls, 1);
        CHECK_EQ(readers, 1);
        CHECK_EQ(functions, 2);  // the storage provider's and the files provider's
        CHECK_EQ(converted, 2);
        CHECK(text.find("return read_place(place, s) == 0 ? disk_bytes(s) : std::nullopt;") != std::string::npos);
    }
}

TEST(a_stuck_drive_has_one_read_and_delays_no_other_disk) {
    SystemClock clock;
    Logger log({}, clock);
    auto disks = std::make_shared<Disks>(std::vector<std::string>{"/mnt/usb3"});
    {
        DiskSpaceService s(disks, true, log, 100ms);
        disks->throws = true;  // a provider that throws does not end the process
        CHECK(wait_for(s, s.begin("usb0")).code() == OutcomeCode::Unavailable);
        disks->throws = false;
        CHECK(wait_for(s, s.begin("usb0")).is_ok());

        const auto first = s.begin("usb3");
        CHECK(!s.poll(first));
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(wait_for(s, first).code() == OutcomeCode::Unavailable);  // the request whose read hangs
        CHECK(std::chrono::steady_clock::now() - t0 < 2s);
        std::vector<DiskSpaceService::Request> more;
        for (int i = 0; i < 50; ++i) more.push_back(s.begin("usb3"));
        CHECK(wait_for(s, s.begin("internal")).is_ok());
        CHECK(!s.poll(s.begin("usb3")));  // a later one has its own wait too
        for (const auto& r : more) CHECK(wait_for(s, r).code() == OutcomeCode::Unavailable);
        CHECK_EQ(disks->calls.load(), 4);  // two of usb0, one of usb3, one of internal

        const auto joined = s.begin("usb3");
        disks->released = true;
        CHECK(disks->idle_soon());
        (void)wait_for(s, joined);
        CHECK(wait_for(s, s.begin("usb3")).is_ok());  // the disk answers again
        disks->released = false;
        (void)s.begin("usb3");
    }  // the service goes first, the stuck call later
    disks->released = true;
    CHECK(disks->idle_soon());
}

// A request that finds a read in progress gets its value when it comes in time.
TEST(disk_requests_share_the_read_in_progress) {
    SystemClock clock;
    Logger log({}, clock);
    auto disks = std::make_shared<Disks>(std::vector<std::string>{"/mnt/ext0"});
    DiskSpaceService s(disks, true, log, 60s);
    const auto a = s.begin("external"), b = s.begin("external");
    CHECK(!s.poll(a) && !s.poll(b));
    disks->released = true;
    CHECK(wait_for(s, a).is_ok() && wait_for(s, b).is_ok());
    CHECK_EQ(disks->calls.load(), 1);
}

// The Bridge with drives whose statfs() never returns, on one connection, with the real limit.
TEST(the_bridge_with_stuck_drives) {
    Config::Features f;
    f.disk_space = true;
    auto disks = std::make_shared<Disks>(std::vector<std::string>{"/mnt/usb3", "/mnt/usb4"});
    {
        nht::Env env(nht::fixture_path(), -1, f, disks);
        REQUIRE(env.rt != nullptr);
        TestClient c(env.bridge());
        auto cred = c.pair(env, "desktop");
        REQUIRE(cred.has_value() && code(c.login(*cred)) == "OK");
        const int threads = threads_now();
        CHECK_EQ(code(c.call_and_wait("storage.getSpace", {{"disk", "internal"}})), "OK");
        const auto t0 = std::chrono::steady_clock::now();
        const json stuck = {{"disk", "usb3"}};
        c.call("storage.getSpace", stuck);
        CHECK(c.response("r-5").is_null());
        for (int i = 0; i < 49; ++i) {
            if (i % 20 == 0) env.clock.advance(1000);  // the request rate limit
            c.call("storage.getSpace", stuck);
        }
        CHECK(threads_settle_at(threads + 1));
        c.call("storage.getSpace", {{"disk", "usb4"}});
        CHECK(threads_settle_at(threads + 2));  // one for each stuck disk
        const json internal = c.call_and_wait("storage.getSpace", {{"disk", "internal"}});
        CHECK_EQ(code(internal), "OK");
        CHECK_EQ(internal["result"]["free_bytes"], 25600);
        CHECK_EQ(code(c.call("system.getStatus")), "OK");
        CHECK(std::chrono::steady_clock::now() - t0 < 1500ms);
        // Asked for with a deadline that passes first.
        c.call("storage.getSpace", stuck, 300);
        env.clock.advance(400);
        env.bridge().tick(c.id);
        CHECK_EQ(code(c.response("r-58")), "DEADLINE_EXCEEDED");

        while (env.bridge().tick(c.id)) std::this_thread::sleep_for(10ms);
        const auto took = std::chrono::steady_clock::now() - t0;
        CHECK(took >= 1900ms && took < 4s);
        for (int i = 5; i < 56; ++i) {
            const json r = c.response("r-" + std::to_string(i));
            CHECK_EQ(code(r), "CAPABILITY_UNAVAILABLE");
        }
        // More waiting than one connection may have in flight (64).
        int limited = 0;
        for (int i = 0; i < 70; ++i) {
            env.clock.advance(50);
            limited += code(c.call("storage.getSpace", stuck)) == "RATE_LIMITED";
        }
        CHECK(limited > 0);
        const auto t1 = std::chrono::steady_clock::now();
        env.rt->stop();
        CHECK(std::chrono::steady_clock::now() - t1 < 2s);
    }  // the Bridge is gone, both reads are not
    CHECK_EQ(disks->running.load(), 2);
    CHECK_EQ(disks->calls.load(), 4);  // two of internal, one of each stuck disk
    disks->released = true;
    CHECK(disks->idle_soon());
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
    auto ask = [&](json disk) { return c.call_and_wait("storage.getSpace", {{"disk", std::move(disk)}}); };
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
