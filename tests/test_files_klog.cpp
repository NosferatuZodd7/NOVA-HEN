// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10; not released, needs hardware test): files metadata and the klog
// relay on the SIMULATED host platform. Path escapes, symbolic links, hidden areas, roots, paging,
// scopes and check order; the relay's ring overflow, cursors and an absent service.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <iterator>
#include <map>
#include <thread>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/services/files.hpp"
#include "nova_hen/services/klog_relay.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nht::TestClient;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

std::string code(const json& r) { return TestClient::code_of(r); }

std::vector<std::string> names(const json& r) {
    std::vector<std::string> out;
    for (auto& e : r["result"]["items"]) out.push_back(e["name"]);
    return out;
}

// A paired, logged-in client with the given scopes on `env`.
std::unique_ptr<TestClient> client(nht::Env& env, std::vector<std::string> scopes) {
    auto c = std::make_unique<TestClient>(env.bridge());
    auto cred = c->pair(env, "desktop", std::move(scopes));
    if (!cred || code(c->login(*cred)) != "OK") return nullptr;
    return c;
}

Outcome<json> wait_for(const FilesService::Later& later) {
    for (;; std::this_thread::sleep_for(std::chrono::milliseconds(1)))
        if (auto a = later()) return *a;
}

struct Provider : IFilesProvider {
    std::vector<FileRoot> r;
    std::vector<std::string> h;
    std::optional<std::uint64_t> free;  // the same for every root
    ProviderSupport support() const override { return {true, true, {}}; }
    std::vector<FileRoot> roots() const override { return r; }
    std::vector<std::string> hidden() const override { return h; }
    std::optional<std::uint64_t> free_bytes(const std::string&) const override { return free; }
};

// The simulated host with its platform id replaced, to see what a console backend gets.
struct AsConsole : IPlatformInfo {
    std::unique_ptr<IPlatformInfo> host;
    std::string platform_id() const override { return "ps4"; }
    Outcome<std::string> firmware_version() const override { return host->firmware_version(); }
    Outcome<std::string> model() const override { return host->model(); }
    Outcome<std::string> os_release() const override { return host->os_release(); }
};

struct KlogPort : IKlogProvider {
    std::uint16_t port = 0;
    ProviderSupport support() const override { return {true, true, {}}; }
    std::uint16_t service_port() const override { return port; }
};

// A stand-in for the activator's klog service: accepts one client and sends `text`.
struct FakeKlogService {
    int fd = -1;
    std::uint16_t port = 0;
    std::thread t;
    explicit FakeKlogService(std::string text) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len = sizeof a;
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd, 1) != 0 ||
            ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0)
            return;
        port = ntohs(a.sin_port);
        t = std::thread([this, text] {
            const int c = ::accept(fd, nullptr, nullptr);
            if (c < 0) return;
            (void)::send(c, text.data(), text.size(), 0);
            char b;
            (void)::recv(c, &b, 1, 0);  // until the relay closes
            ::close(c);
        });
    }
    ~FakeKlogService() {
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
        if (t.joinable()) t.join();
    }
};

// A loopback port nothing listens on (bound, then closed again).
std::uint16_t closed_port() {
    FakeKlogService s("");
    return s.port;
}

// Waits until the relay has received `n` lines (the fake service sends at once), counted from the first.
json read_all(KlogRelay& k, std::size_t n) {
    json r;
    for (int i = 0; i < 200; ++i) {
        r = k.read(0, 200).value();
        if (r["items"].size() + r["lost"].get<std::size_t>() >= n) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return r;
}

}  // namespace

TEST(files_roots_and_listing) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    auto c = client(env, {"READ_SYSTEM", "READ_FILES"});
    REQUIRE(c != nullptr);
    CHECK(c->granted == json({"READ_SYSTEM", "READ_FILES"}));
    auto roots = c->call("files.roots");
    REQUIRE(code(roots) == "OK");
    CHECK(roots["result"]["roots"] == json::parse(R"([{"id":"sim0","available":true,"writable":false,"free_bytes":8589934592},
                                                     {"id":"usb7","available":false,"writable":false}])"));
    // The provider's hidden folder is left out; links are listed as links, never followed.
    auto top = c->call_and_wait("files.list", {{"root", "sim0"}});
    CHECK(names(top) == std::vector<std::string>({"escape-link", "inside-link", "music", "readme.txt"}));
    CHECK(top["result"]["next_cursor"].is_null());
    CHECK_EQ(top["result"]["items"][0]["type"], "symlink");
    auto st = c->call_and_wait("files.stat", {{"root", "sim0"}, {"path", "readme.txt"}});
    CHECK_EQ(st["result"]["type"], "file");
    CHECK_EQ(st["result"]["size"], 10);
    CHECK(st["result"].contains("mtime"));
    CHECK_EQ(c->call_and_wait("files.stat", {{"root", "sim0"}, {"path", "escape-link"}})["result"]["type"], "symlink");
    CHECK_EQ(c->call_and_wait("files.stat", {{"root", "sim0"}})["result"]["type"], "dir");
}

TEST(files_paging) {
    nht::Env env;
    auto c = client(env, {"READ_FILES"});
    REQUIRE(c != nullptr);
    auto p1 = c->call_and_wait("files.list", {{"root", "sim0"}, {"path", "music"}, {"limit", 2}});
    CHECK(names(p1) == std::vector<std::string>({"one.flac", "three.flac"}));
    REQUIRE(p1["result"]["next_cursor"] == "2");
    auto p2 = c->call_and_wait("files.list", {{"root", "sim0"}, {"path", "music"}, {"limit", 2}, {"cursor", "2"}});
    CHECK(names(p2) == std::vector<std::string>({"two.flac"}));
    CHECK(p2["result"]["next_cursor"].is_null());
    CHECK(names(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", "music"}, {"cursor", "9"}})).empty());
    for (json bad : {json(0), json(201), json("2")})
        CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"limit", bad}})), "INVALID_REQUEST");
    for (json bad : {json("x"), json("-1"), json(""), json(2), json("1234567890")})
        CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"cursor", bad}})), "INVALID_REQUEST");
}

TEST(files_path_escapes_and_links) {
    nht::Env env;
    auto c = client(env, {"READ_FILES"});
    REQUIRE(c != nullptr);
    // Lexical: rejected before the root is touched, even for an unknown root.
    for (const char* p : {"..", "../x", "music/../..", "./music", "/etc", "music/", "a//b", "a\\b", "a\nb"}) {
        CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", p}})), "INVALID_REQUEST");
        CHECK_EQ(code(c->call_and_wait("files.stat", {{"root", "nope"}, {"path", p}})), "INVALID_REQUEST");
    }
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", 5}})), "INVALID_REQUEST");
    CHECK_EQ(code(c->call_and_wait("files.list", json::object())), "INVALID_REQUEST");
    // Links are never followed, inside or outside the root; hidden areas look missing.
    for (const char* p : {"escape-link", "escape-link/etc", "inside-link", "inside-link/one.flac", "private",
                          "private/secret.txt", "missing", "readme.txt/x"})
        CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", p}})), "NOT_FOUND");
    for (const char* p : {"escape-link/etc", "inside-link/one.flac", "private", "private/secret.txt"})
        CHECK_EQ(code(c->call_and_wait("files.stat", {{"root", "sim0"}, {"path", p}})), "NOT_FOUND");
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", "readme.txt"}})), "NOT_FOUND");  // not a dir
    // A directory swapped for a link after pairing is refused too.
    const std::string sim = env.files.path + "/sim";
    fs::rename(sim + "/music", sim + "/music-real");
    fs::create_directory_symlink("/", sim + "/music");
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", "music"}})), "NOT_FOUND");
    CHECK_EQ(code(c->call_and_wait("files.stat", {{"root", "sim0"}, {"path", "music/etc"}})), "NOT_FOUND");
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}, {"path", "music-real"}})), "OK");
}

TEST(files_root_states) {
    nht::Env env;
    auto c = client(env, {"READ_FILES"});
    REQUIRE(c != nullptr);
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "nope"}})), "NOT_FOUND");
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "usb7"}})), "CAPABILITY_UNAVAILABLE");
    CHECK_EQ(code(c->call_and_wait("files.stat", {{"root", "usb7"}, {"path", "x"}})), "CAPABILITY_UNAVAILABLE");
    // A mount-point root is available only while a different file system is mounted there.
    const std::string sim = env.files.path + "/sim";
    fs::create_directory(sim + "-usb7");
    env.rt->files().probe();
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "usb7"}})), "CAPABILITY_UNAVAILABLE");
    // A root that is gone (or became a link) is unavailable, and the change is announced. (The 5 s poller may
    // see a change first, so the counts are checked, not probe()'s result.)
    std::atomic<int> changed{0};
    env.rt->bus().subscribe("files.roots_changed", [&](const BusEvent&) { ++changed; });
    fs::rename(sim, sim + "-moved");
    fs::create_directory_symlink(sim + "-moved", sim);
    env.rt->files().probe();
    CHECK_EQ(changed.load(), 1);
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}})), "CAPABILITY_UNAVAILABLE");
    fs::remove(sim);
    fs::rename(sim + "-moved", sim);
    env.rt->files().probe();
    CHECK_EQ(changed.load(), 2);
    CHECK_EQ(code(c->call_and_wait("files.list", {{"root", "sim0"}})), "OK");
}

TEST(files_free_space_moves_of_64_mib_are_announced) {
    nht::TempDir d;
    auto provider = std::make_shared<Provider>();
    Provider& p = *provider;
    p.r = {{"d", d.path, false}, {"gone", d.path + "/missing", false}};
    p.free = 1000ull << 20;
    EventBus bus;
    int changed = 0;
    bus.subscribe("files.roots_changed", [&](const BusEvent&) { ++changed; });
    FilesService f(provider, d.path + "/nova", bus);
    json roots = f.roots()["roots"];
    CHECK_EQ(roots[0]["free_bytes"], 1000ull << 20);
    CHECK(!roots[1].contains("free_bytes"));  // only for an available root
    // Small moves add up against the value at the last event, not the last check.
    for (int i = 0; i < 3; ++i) {
        p.free = *p.free - (20ull << 20);
        CHECK(!f.probe());
    }
    CHECK_EQ(f.roots()["roots"][0]["free_bytes"], 940ull << 20);  // the exact value is still served
    p.free = *p.free - (4ull << 20);
    CHECK(f.probe());
    CHECK(!f.probe());
    p.free = *p.free + (64ull << 20);
    CHECK(f.probe());
    p.free.reset();  // unknown now: announced once
    CHECK(f.probe());
    CHECK(!f.roots()["roots"][0].contains("free_bytes"));
    CHECK(!f.probe());
    CHECK_EQ(changed, 3);
}

TEST(files_and_discovery_stay_off_on_a_console_unless_the_config_turns_them_on) {
    for (bool on : {false, true}) {
        nht::TempDir data, files;
        host::HostOptions ho;
        ho.fixture_path = nht::fixture_path();
        ho.data_dir = data.path;
        ho.files_dir = files.path + "/sim";
        auto p = host::make_host_platform(ho);
        REQUIRE(p.is_ok());
        Platform plat = std::move(p.value());
        auto info = std::make_unique<AsConsole>();
        info->host = std::move(plat.info);
        plat.info = std::move(info);
        RuntimeOptions ro;
        ro.data_dir = data.path;
        Config::Features ft;
        ft.files = ft.discovery = on;
        ro.features = ft;
        auto rt = Runtime::create(std::move(plat), ro);
        REQUIRE(rt.is_ok());
        auto s = rt.value()->files().support();
        CHECK_EQ(s.supported, on);
        if (!on) CHECK(s.limitations.at(0).find("features.files") != std::string::npos);
        CHECK_EQ(rt.value()->files().roots()["roots"].size(), on ? 2u : 0u);
        auto ds = rt.value()->platform().discovery->support();
        CHECK_EQ(ds.supported, on);
        if (!on) CHECK(ds.limitations.at(0).find("features.discovery") != std::string::npos);
    }
}

TEST(discovery_probe_redacts_before_anything_leaves) {
    {  // Built-in fixture: no discovery provider.
        nht::Env env("");
        auto c = client(env, {"READ_SYSTEM"});
        REQUIRE(c != nullptr);
        CHECK_EQ(code(c->call("discovery.probe")), "CAPABILITY_UNSUPPORTED");
    }
    nht::Env env;
    {  // READ_DISCOVERY is opt-in: a default pairing lacks it.
        auto c = client(env, {"READ_SYSTEM"});
        REQUIRE(c != nullptr);
        CHECK_EQ(code(c->call("discovery.probe")), "PERMISSION_DENIED");
    }
    auto c = client(env, {"READ_DISCOVERY"});
    REQUIRE(c != nullptr);
    auto r = c->call("discovery.probe");
    REQUIRE(code(r) == "OK");
    const json& res = r["result"];
    CHECK_EQ(res["redaction"], "v1");
    REQUIRE(res["items"].size() == std::size(nova::protocol::kDiscoveryKeys));
    std::map<std::string, json> by_key;
    for (std::size_t i = 0; i < res["items"].size(); ++i) {
        CHECK_EQ(res["items"][i]["key"], std::string(nova::protocol::kDiscoveryKeys[i].key));
        by_key[res["items"][i]["key"]] = res["items"][i];
    }
    CHECK_EQ(by_key["sysctl.kern.version"]["value"],
             "FreeBSD 9.0-RELEASE #0: Mon Jan  1 00:00:00 UTC 2026    <account>:<path>");
    CHECK_EQ(by_key["sysctl.hw.model"]["value"], "Simulated CPU (serial <id>, lan <mac>, peer <ipv4>)");
    CHECK_EQ(by_key["sysctl.hw.physmem"]["value"], 8589934592ll);
    CHECK_EQ(by_key["sysctl.hw.pagesize"]["status"], "unavailable");
    CHECK_EQ(by_key["temperature.cpu"]["status"], "unavailable");  // the fixture's value is estimated
    CHECK_EQ(by_key["temperature.soc"]["status"], "missing");
    CHECK_EQ(by_key["title.running"]["value"], true);
    CHECK_EQ(by_key["title.id"]["value"], "SIMU00001");
    CHECK_EQ(by_key["firmware"]["value"], "simulated-11.00");
    const std::string all = res.dump();
    for (const char* secret : {"192.0.2.17", "00:00:5e", "AB12CD34EF56", "build-host", "builder", "/usr/obj", "Simulated Title One"})
        CHECK(all.find(secret) == std::string::npos);
    // One probe per device in 10 s.
    auto again = c->call("discovery.probe");
    CHECK_EQ(code(again), "RATE_LIMITED");
    CHECK(again["error"]["details"]["retry_after_ms"].get<long long>() > 0);
    env.clock.advance(10'000);
    CHECK_EQ(code(c->call("discovery.probe")), "OK");
}

TEST(files_never_show_nova_data_or_kernel_trees) {
    nht::TempDir d;
    const std::string nova = d.path + "/nova", other = d.path + "/other";
    REQUIRE(make_dirs(nova).is_ok() && make_dirs(other + "/sub").is_ok());
    REQUIRE(write_file_atomic(nova + "/devices.json", "{}").is_ok());
    auto provider = std::make_shared<Provider>();
    Provider& p = *provider;
    p.r = {{"nova", nova, false}, {"parent", d.path, false}, {"inside", nova + "/x", false}, {"dev", "/dev", false},
           {"rel", "relative", false}};
    p.h = {other + "/sub"};
    EventBus bus;
    FilesService f(provider, nova, bus);
    json roots = f.roots()["roots"];
    for (auto& r : roots) CHECK_EQ(r["available"], r["id"] == "parent");
    auto top = wait_for(f.list("parent", "", 0, 50)).value();
    REQUIRE(top["items"].size() == 1);
    CHECK_EQ(top["items"][0]["name"], "other");
    CHECK(wait_for(f.list("parent", "other", 0, 50)).value()["items"].empty());
    CHECK(wait_for(f.stat("parent", "nova")).code() == OutcomeCode::NotFound);
    CHECK(wait_for(f.stat("parent", "nova/devices.json")).code() == OutcomeCode::NotFound);
    CHECK(wait_for(f.stat("parent", "other/sub")).code() == OutcomeCode::NotFound);
    CHECK(wait_for(f.list("nova", "", 0, 50)).code() == OutcomeCode::Unavailable);
}

TEST(files_check_order_and_scopes) {
    {  // Built-in fixture: no files provider. Unsupported comes before the scope and the params.
        nht::Env env("");
        auto c = client(env, {"READ_SYSTEM"});
        REQUIRE(c != nullptr);
        for (const char* m : {"files.roots", "files.list", "files.stat"})
            CHECK_EQ(code(c->call(m, {{"root", 5}})), "CAPABILITY_UNSUPPORTED");
        CHECK_EQ(code(c->call("klog.read", {{"limit", 0}})), "CAPABILITY_UNSUPPORTED");
    }
    nht::Env env;
    {  // READ_FILES is never a default: tv and desktop defaults lack it.
        auto c = std::make_unique<TestClient>(env.bridge());
        auto cred = c->pair(env, "desktop");
        REQUIRE(cred.has_value());
        CHECK(std::find(c->granted.begin(), c->granted.end(), "READ_FILES") == c->granted.end());
        REQUIRE(code(c->login(*cred)) == "OK");
        CHECK_EQ(code(c->call("files.roots")), "PERMISSION_DENIED");
        CHECK_EQ(code(c->call_and_wait("files.list", {{"root", 5}})), "PERMISSION_DENIED");  // scope before params
    }
    {  // READ_KERNEL_LOG is privileged: not granted without the (simulated) console approval.
        auto c = client(env, {"READ_FILES", "READ_KERNEL_LOG"});
        REQUIRE(c != nullptr);
        CHECK(c->granted == json({"READ_FILES"}));
        CHECK_EQ(code(c->call("klog.read")), "PERMISSION_DENIED");
    }
    env.approve = true;
    auto c = client(env, {"READ_KERNEL_LOG"});
    REQUIRE(c != nullptr);
    CHECK(c->granted == json({"READ_KERNEL_LOG"}));
}

TEST(klog_ring_overflow_and_cursors) {
    std::string text;
    for (int i = 0; i < 5; ++i) text += "line " + std::to_string(i) + (i == 4 ? " from 192.0.2.9" : "") + "\r\n";
    text += std::string("bad \xff\xfe utf8 \x01 ctrl\n") + std::string(600, 'x') + "\npartial";
    FakeKlogService svc(text);
    REQUIRE(svc.port != 0);
    KlogPort p;
    p.port = svc.port;
    ManualClock clock;
    KlogRelay k(&p, clock, KlogRelay::Options{4, 512, 5000});
    CHECK(k.support().available);  // not started yet
    REQUIRE(k.ensure_connected(2000));
    json r = read_all(k, 7);
    CHECK_EQ(r["lost"], 3);  // 7 complete lines, 4 kept; "partial" has no line break yet
    REQUIRE(r["items"].size() == 4);
    CHECK_EQ(r["items"][0]["text"], "line 3");
    CHECK_EQ(r["items"][1]["text"], "line 4 from <ipv4>");  // redaction v1 before the line is kept
    CHECK_EQ(r["redaction"], "v1");
    const std::string bad = r["items"][2]["text"];
    CHECK(bad.find("bad ?? utf8") == 0 && bad.find('\x01') == std::string::npos);
    CHECK_EQ(r["items"][3]["text"].get<std::string>().size(), 256u);  // cut to 512 bytes, then to 256 by redaction
    const std::string next = r["next_cursor"];
    // From the cursor: nothing new, nothing lost; the same cursor again.
    auto at = k.parse_cursor(next);
    REQUIRE(at.has_value());
    json again = k.read(at, 10).value();
    CHECK(again["items"].empty());
    CHECK_EQ(again["lost"], 0);
    CHECK_EQ(again["next_cursor"], next);
    // An old cursor reports what the ring dropped; limit pages.
    json old = k.read(0, 2).value();
    CHECK_EQ(old["lost"], 3);
    CHECK_EQ(old["items"].size(), 2u);
    // Cursors of another run, malformed or ahead of the newest line are refused.
    const std::string run = next.substr(0, next.find('.'));
    for (std::string bad_cursor : {std::string("1.0"), run + ".", run + ".x", run + ".99", run, run + ".-1", std::string("")})
        CHECK(!k.parse_cursor(bad_cursor).has_value());
    k.stop();
}

TEST(klog_service_absent) {
    KlogPort p;
    p.port = closed_port();
    REQUIRE(p.port != 0);
    ManualClock clock;
    KlogRelay k(&p, clock, KlogRelay::Options{10, 512, 50});
    CHECK(!k.ensure_connected(1000));
    CHECK(!k.support().available);
    CHECK(k.read(std::nullopt, 10).code() == OutcomeCode::Unavailable);
    KlogRelay none(nullptr, clock);
    CHECK(!none.support().supported);
    CHECK(!none.ensure_connected(10));
    KlogPort zero;  // supported, but no service port configured
    KlogRelay off(&zero, clock);
    CHECK(!off.support().available);
}

TEST(klog_through_the_bridge) {
    {  // Service off: an error, never an empty success; the manifest then says unavailable.
        nht::Env env(nht::fixture_path(), closed_port());
        env.approve = true;
        auto c = client(env, {"READ_KERNEL_LOG", "READ_SYSTEM"});
        REQUIRE(c != nullptr);
        CHECK_EQ(code(c->call("klog.read")), "CAPABILITY_UNAVAILABLE");
        bool seen = false;
        const json caps = c->call("system.getCapabilities")["result"]["capabilities"];
        for (auto& cap : caps)
            if (cap["id"] == "klog.read") {
                seen = true;
                CHECK_EQ(cap["available"], false);
                CHECK_EQ(cap["version"], "1.2");
            }
        CHECK(seen);
    }
    FakeKlogService svc("hello\nworld\n");
    nht::Env env(nht::fixture_path(), svc.port);
    env.approve = true;
    auto c = client(env, {"READ_KERNEL_LOG"});
    REQUIRE(c != nullptr);
    CHECK_EQ(code(c->call("klog.read", {{"limit", 201}})), "INVALID_REQUEST");
    CHECK_EQ(code(c->call("klog.read", {{"cursor", "zz.0"}})), "INVALID_REQUEST");
    CHECK_EQ(code(c->call("klog.read", {{"cursor", 3}})), "INVALID_REQUEST");
    json r;
    for (int i = 0; i < 200; ++i) {
        r = c->call("klog.read");
        if (code(r) == "OK" && r["result"]["items"].size() == 2) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(code(r) == "OK");
    CHECK_EQ(r["result"]["items"][1]["text"], "world");
    auto next = c->call("klog.read", {{"cursor", r["result"]["next_cursor"]}});
    CHECK(code(next) == "OK" && next["result"]["items"].empty() && next["result"]["lost"] == 0);
    env.rt->stop();
}

NHT_MAIN()
