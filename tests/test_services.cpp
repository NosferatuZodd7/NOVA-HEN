// SPDX-License-Identifier: GPL-3.0-or-later
// Plugin health/quarantine, update staging, recovery, telemetry, storage,
// game context and host-platform outcomes.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <map>
#include <thread>

#include <nova/protocol/crypto.hpp>

#include "nova_hen/common/bounds.hpp"
#include "nova_hen/common/fs.hpp"
#include "nova_hen/services/game_context.hpp"
#include "nova_hen/services/plugin_manager.hpp"
#include "nova_hen/services/recovery.hpp"
#include "nova_hen/services/storage.hpp"
#include "nova_hen/services/telemetry.hpp"
#include "nova_hen/services/updates.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
Platform host_platform(const std::string& data_dir, const std::string& fixture = nht::fixture_path()) {
    host::HostOptions o;
    o.fixture_path = fixture;
    o.data_dir = data_dir;
    o.files_dir = data_dir + "/sim-files";  // stays inside the temp dir
    return std::move(host::make_host_platform(o).value());
}

void make_package(const std::string& data_dir, const std::string& name, const std::string& version,
                  const std::string& content, const std::string& claimed_sha = "") {
    const std::string dir = data_dir + "/updates/inbox/" + name;
    REQUIRE(write_file_atomic(dir + "/bin/nova.elf", content).is_ok());
    std::string sha = claimed_sha.empty() ? nova::protocol::to_hex(nova::protocol::sha256(content)) : claimed_sha;
    json m = {{"name", "nova-hen"}, {"version", version}, {"files", {{{"path", "bin/nova.elf"}, {"sha256", sha}, {"size", content.size()}}}}};
    REQUIRE(write_file_atomic(dir + "/manifest.json", m.dump()).is_ok());
}
}  // namespace

TEST(plugin_quarantine_after_repeated_failures) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    EventBus bus;
    int failed_events = 0;
    bus.subscribe("plugin.failed", [&](const BusEvent&) { ++failed_events; });
    PluginManager pm(*p.plugins, bus, d.path + "/plugins.json", 3);
    for (int i = 0; i < 4; ++i) REQUIRE(pm.refresh(true).is_ok());
    auto broken = pm.get("sim.broken").value();
    CHECK(broken.quarantined);
    CHECK_EQ(broken.consecutive_failures, 3);
    CHECK_EQ(broken.last_result, "skipped_quarantined");
    CHECK_EQ(failed_events, 3);
    CHECK_EQ(pm.get("sim.overlay").value().last_result, "loaded");
    CHECK_EQ(PluginManager::health_json(broken)["isolation"], "none");
    // State survives a restart.
    PluginManager pm2(*p.plugins, bus, d.path + "/plugins.json", 3);
    REQUIRE(pm2.refresh(true).is_ok());
    CHECK(pm2.get("sim.broken").value().quarantined);
    // Explicit enable clears quarantine.
    CHECK(pm2.set_enabled("sim.broken", true).is_ok());
    CHECK(!pm2.get("sim.broken").value().quarantined);
    CHECK(!pm2.set_enabled("nope", true).is_ok());
}

// PROTOCOL.md Appendix B: plugins.list holds at most 64 plugins of at most 2 KiB each.
TEST(plugin_list_is_bounded) {
    struct ManyPlugins : IPluginProvider {
        ProviderSupport support() const override { return {true, true, {}}; }
        Outcome<std::vector<PluginDescriptor>> discover() const override {
            std::vector<PluginDescriptor> v{{"huge", std::string(3000, 'n'), "1.0", "1"}};
            for (int i = 0; i < 70; ++i) v.push_back({"p" + std::to_string(i), "plugin", "1.0", "1"});
            return Outcome<std::vector<PluginDescriptor>>::ok(v);
        }
        Status load(const std::string&) override { return ok_status(); }
    } provider;
    nht::TempDir d;
    EventBus bus;
    PluginManager pm(provider, bus, d.path + "/plugins.json", 3);
    REQUIRE(pm.refresh(true).is_ok());
    const auto list = pm.list();
    CHECK_EQ(list.size(), kMaxPlugins);
    CHECK(!pm.get("huge").is_ok());
    for (const auto& r : list) CHECK(fits_list_item(PluginManager::to_json(r)));
}

TEST(update_stage_verify_and_keep_previous) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    EventBus bus;
    int completed = 0;
    bus.subscribe("update.completed", [&](const BusEvent&) { ++completed; });
    UpdateStager st(d.path, *p.updates, bus);
    make_package(d.path, "pkg1", "0.2.0", "version two");
    auto r = st.stage("pkg1");
    REQUIRE(r.is_ok());
    CHECK_EQ(r.value()["version"], "0.2.0");
    CHECK(r.value()["activation"].get<std::string>().find("pending") == 0);  // host cannot restart NOVA
    CHECK_EQ(read_file(d.path + "/updates/current/bin/nova.elf").value(), "version two");
    make_package(d.path, "pkg2", "0.3.0", "version three");
    REQUIRE(st.stage("pkg2").is_ok());
    CHECK_EQ(read_file(d.path + "/updates/current/bin/nova.elf").value(), "version three");
    CHECK_EQ(read_file(d.path + "/updates/previous/bin/nova.elf").value(), "version two");
    CHECK(st.rollback().is_ok());
    CHECK_EQ(read_file(d.path + "/updates/current/bin/nova.elf").value(), "version two");
    CHECK_EQ(completed, 2);
}

TEST(update_verify_failure_leaves_current_untouched) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    EventBus bus;
    UpdateStager st(d.path, *p.updates, bus);
    make_package(d.path, "good", "0.2.0", "good");
    REQUIRE(st.stage("good").is_ok());
    make_package(d.path, "tampered", "0.4.0", "tampered", std::string(64, '0'));
    auto r = st.stage("tampered");
    CHECK(!r.is_ok());
    CHECK(r.message().find("sha256 mismatch") != std::string::npos);
    CHECK_EQ(read_file(d.path + "/updates/current/bin/nova.elf").value(), "good");
    CHECK(!fs::exists(d.path + "/updates/.staging-0.4.0"));
}

TEST(update_rejects_path_escape_and_bad_manifest) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    EventBus bus;
    UpdateStager st(d.path, *p.updates, bus);
    CHECK(st.stage("../etc").code() == OutcomeCode::PermissionDenied);
    const std::string dir = d.path + "/updates/inbox/evil";
    json m = {{"name", "nova-hen"}, {"version", "1.0.0"}, {"files", {{{"path", "../../escape"}, {"sha256", std::string(64, 'a')}}}}};
    REQUIRE(write_file_atomic(dir + "/manifest.json", m.dump()).is_ok());
    CHECK(st.stage("evil").message().find("rejected") != std::string::npos);
    m = {{"name", "other"}, {"version", "1.0.0"}, {"files", json::array()}};
    REQUIRE(write_file_atomic(dir + "/manifest.json", m.dump()).is_ok());
    CHECK(st.stage("evil").message() == "manifest invalid");
    CHECK(st.stage("absent").code() == OutcomeCode::Unavailable);
}

namespace {
// A clock whose boot time can be moved: wall_ms - mono_ms is the boot time RecoveryService compares.
struct BootClock final : IClock {
    std::int64_t mono = 5'000, boot = 1'800'000'000'000;
    std::int64_t mono_ms() const override { return mono; }
    std::int64_t wall_ms() const override { return boot + mono; }
};
}  // namespace

TEST(recovery_detects_unclean_shutdown_and_restores_config) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    BootClock clock;
    {
        RecoveryService r(d.path, *p.recovery, clock);
        CHECK(!r.begin_run());
        // no end_run(): simulated crash
    }
    clock.mono += 30'000;  // same boot, later
    RecoveryService r2(d.path, *p.recovery, clock);
    CHECK(r2.begin_run());
    CHECK(!r2.previous_run_ended_by_restart());
    CHECK(r2.safe_mode());
    r2.end_run();
    REQUIRE(write_file_atomic(d.path + "/config.json", R"({"schema_version":2})").is_ok());
    CHECK(r2.save_last_good("config.json").is_ok());
    REQUIRE(write_file_atomic(d.path + "/config.json", "garbage").is_ok());
    CHECK(r2.restore_last_good("config.json").is_ok());
    CHECK_EQ(read_file(d.path + "/config.json").value(), R"({"schema_version":2})");
    CHECK(!r2.save_last_good("../x").is_ok());
}

TEST(runtime_restores_corrupt_config_from_last_good) {
    nht::TempDir keep;
    std::string dir;
    {
        nht::Env env;
        REQUIRE(env.rt != nullptr);
        dir = env.dir.path;
        env.rt.reset();
        REQUIRE(write_file_atomic(dir + "/config.json", "{corrupt").is_ok());
        host::HostOptions ho;
        ho.data_dir = dir;
        RuntimeOptions ro;
        ro.data_dir = dir;
        auto rt = Runtime::create(std::move(host::make_host_platform(ho).value()), ro);
        REQUIRE(rt.is_ok());
        CHECK(json::parse(read_file(dir + "/config.json").value())["schema_version"] == 2);
        CHECK(!rt.value()->safe_mode());
    }
}

TEST(recovery_marker_from_an_earlier_boot_is_a_restart_not_a_crash) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    BootClock clock;
    {
        RecoveryService r(d.path, *p.recovery, clock);
        CHECK(!r.begin_run());  // ended by a restart: no end_run()
    }
    clock.boot += 3'600'000;  // the machine started again an hour later
    clock.mono = 20'000;
    RecoveryService r2(d.path, *p.recovery, clock);
    CHECK(!r2.begin_run());
    CHECK(!r2.safe_mode());
    CHECK(r2.previous_run_ended_by_restart());

    clock.boot += 45'000;  // within the tolerance: clock corrections, still this boot
    RecoveryService r3(d.path, *p.recovery, clock);
    CHECK(r3.begin_run());
    CHECK(r3.safe_mode());
}

TEST(recovery_marker_of_an_older_version_still_means_unclean) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    BootClock clock;
    REQUIRE(write_file_atomic(d.path + "/.running", "1").is_ok());  // what earlier versions wrote
    RecoveryService r(d.path, *p.recovery, clock);
    CHECK(r.begin_run());
    CHECK(!r.previous_run_ended_by_restart());
}

// Whatever its port or address, a second copy must not touch the first one's files.
TEST(second_copy_on_the_same_data_leaves_everything_alone) {
    nht::TempDir d;
    auto start = [&](int port) -> std::unique_ptr<Runtime> {
        RuntimeOptions ro;
        ro.data_dir = d.path;
        ro.port = port;
        auto rt = Runtime::create(host_platform(d.path), ro);
        return rt.is_ok() ? std::move(rt.value()) : nullptr;
    };
    auto first = start(0);
    REQUIRE(first && first->start_server().is_ok());
    auto files = [&] {
        std::map<std::string, std::string> out;
        for (const auto& e : fs::recursive_directory_iterator(d.path))
            if (e.is_regular_file()) out[e.path().string()] = read_file(e.path().string()).value();
        return out;
    };
    const auto before = files();
    CHECK(before.count(d.path + "/.running") == 1);
    CHECK(start(first->port()) == nullptr);
    CHECK(start(0) == nullptr);
    CHECK(files() == before);
    first.reset();
    CHECK(!path_exists(d.path + "/.running"));
    auto next = start(0);  // the lock went with the first
    CHECK(next && next->start_server().is_ok());
}

TEST(port_taken_by_another_program_leaves_the_running_marker) {
    nht::TempDir d, other;
    auto start = [&](const std::string& dir, int port) {
        RuntimeOptions ro;
        ro.data_dir = dir;
        ro.port = port;
        return std::move(Runtime::create(host_platform(dir), ro).value());
    };
    auto holder = start(other.path, 0);
    REQUIRE(holder->start_server().is_ok());
    CHECK(!start(d.path, holder->port())->start_server().is_ok());
    CHECK(path_exists(d.path + "/.running"));
}

// Self-heal: a broken listening socket is opened again on the same port, with system.getHealth "degraded"
// meanwhile (the failure is injected: shutdown() on the socket, then two failed reopen attempts).
TEST(listener_reopens_after_a_failure_and_reports_degraded_meanwhile) {
    nht::TempDir d;
    RuntimeOptions ro;
    ro.data_dir = d.path;
    // Below the range the system gives to outgoing connections: one of another program could take it while it is closed.
    ro.port = 20000 + ::getpid() % 10000;
    auto made = Runtime::create(host_platform(d.path), ro);
    REQUIRE(made.is_ok());
    auto& rt = *made.value();
    REQUIRE(rt.start_server().is_ok());
    const std::uint16_t port = rt.port();
    auto connects = [port] {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const bool ok = ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
        ::close(fd);
        return ok;
    };
    auto listener = [&rt] {
        const json h = rt.diagnostics().health();
        for (const auto& c : h["checks"])
            if (c["id"] == "listener") return c;
        return json();
    };
    auto wait_for = [](auto cond) {
        for (int i = 0; i < 1000 && !cond(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return cond();
    };
    CHECK(connects());
    CHECK_EQ(listener()["status"], "ok");
    rt.server()->inject_listener_failure(2);
    REQUIRE(wait_for([&] { return rt.server()->degraded(); }));
    CHECK_EQ(listener()["status"], "degraded");
    CHECK_EQ(rt.diagnostics().health()["status"], "degraded");
    REQUIRE(wait_for([&] { return !rt.server()->degraded(); }));  // after about 250 + 500 + 1000 ms
    CHECK_EQ(rt.port(), port);
    CHECK(connects());
    CHECK_EQ(listener()["status"], "ok");
    rt.stop();
}

// The disk with NOVA's own data stops answering: the health says so after 2 s, and NOVA still stops.
TEST(a_stuck_data_directory_is_reported_and_stops_nothing) {
    struct Stuck : IStorageProvider {
        std::atomic<bool> released{false};
        mutable std::atomic<int> running{0};
        ProviderSupport support() const override { return {true, true, {}}; }
        std::vector<StorageRoot> roots() const override { return {}; }
        Outcome<std::uint64_t> free_bytes(const std::string&) const override {
            ++running;
            while (!released) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            --running;
            return Outcome<std::uint64_t>::ok(1ull << 30);
        }
    };
    auto disk = std::make_shared<Stuck>();
    nht::TempDir d;
    Platform p = host_platform(d.path);
    p.storage = disk;
    RuntimeOptions o;
    o.data_dir = d.path;
    auto made = Runtime::create(std::move(p), o);
    REQUIRE(made.is_ok());
    auto storage = [&] {
        const json h = made.value()->diagnostics().health();
        for (const auto& c : h["checks"])
            if (c["id"] == "storage") return c;
        return json();
    };
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    CHECK(storage() == json({{"id", "storage"}, {"status", "degraded"}, {"message", "free space unknown: the disk does not answer"}}));
    CHECK(storage()["status"] == "degraded");
    CHECK(Clock::now() - t0 < std::chrono::seconds(8));
    CHECK_EQ(disk->running.load(), 1);  // one read, however often it is asked
    const auto t1 = Clock::now();
    made.value().reset();
    CHECK(Clock::now() - t1 < std::chrono::seconds(4));
    CHECK_EQ(disk->running.load(), 1);  // NOVA is gone, the call is not
    disk->released = true;
    for (int i = 0; i < 500 && disk->running; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK_EQ(disk->running.load(), 0);
}

TEST(telemetry_quality_is_explicit) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    ManualClock clock;
    TelemetryService t(*p.telemetry, clock, [] { return 3; });
    auto m = t.metrics();
    REQUIRE(m.size() == 4);
    CHECK(m[0].quality == MetricQuality::Measured);
    CHECK_EQ(*m[1].value, 3.0);
    CHECK(m[2].quality == MetricQuality::Estimated);  // fixture data is never "measured"
    CHECK(m[3].quality == MetricQuality::Unavailable);
    CHECK(TelemetryService::to_json(m[3])["value"].is_null());
}

TEST(storage_only_allow_listed_roots) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    StorageService s(*p.storage);
    CHECK(s.resolve("nova-data", "reports/a.json", true).is_ok());
    CHECK(s.resolve("nova-data", "../../etc/passwd", false).code() == OutcomeCode::PermissionDenied);
    CHECK(s.resolve("system", "x", false).code() == OutcomeCode::PermissionDenied);
    CHECK(s.describe().is_ok());
}

TEST(game_context_and_pagination) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    EventBus bus;
    int started = 0;
    bus.subscribe("game.started", [&](const BusEvent& e) { started += e.source == "platform"; });
    GameContextService g(*p.games, *p.events, bus);
    CHECK_EQ(g.active().value()["title_id"], "SIMU00001");
    auto page = g.library("", 2).value();
    CHECK_EQ(page["items"].size(), 2u);
    CHECK_EQ(page["next_cursor"], "2");
    auto last = g.library("2", 2).value();
    CHECK_EQ(last["items"].size(), 1u);
    CHECK(!last.contains("next_cursor"));
    host::host_emit_event(*p.events, {"game.started", {{"title_id", "SIMU00002"}}});
    CHECK_EQ(started, 1);
}

TEST(host_outcomes_are_typed_never_fake) {
    nht::TempDir d;
    Platform p = host_platform(d.path);
    CHECK(p.capture->capture_screenshot().code() == OutcomeCode::Unsupported);
    CHECK(!p.capture->support().supported);
    CHECK(p.updates->request_activation().code() == OutcomeCode::Unsupported);
    CHECK(p.processes->list_processes().is_ok());
    // A fixture can declare an unavailable provider or a backend error.
    const std::string f = d.path + "/fx.json";
    REQUIRE(write_file_atomic(f, R"({"fixture_version":1,"games":{"supported":true,"available":false},
        "plugins":{"supported":true,"error":"disk gone"}})").is_ok());
    Platform q = host_platform(d.path, f);
    CHECK(q.games->active_game().code() == OutcomeCode::Unavailable);
    CHECK(q.plugins->discover().code() == OutcomeCode::BackendError);
    CHECK(q.telemetry->sample().code() == OutcomeCode::Unsupported);
    CHECK(q.info->firmware_version().code() == OutcomeCode::Unsupported);
    host::HostOptions bad;
    bad.fixture_path = d.path + "/missing.json";
    CHECK(!host::make_host_platform(bad).is_ok());
}

NHT_MAIN()

TEST(pairing_code_channel_must_be_a_connected_socket) {
    int sv[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    CHECK(is_connected_socket(sv[0]));  // like a loader's TCP connection
    int lone = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(!is_connected_socket(lone));  // never connected
    int p[2];
    REQUIRE(::pipe(p) == 0);
    CHECK(!is_connected_socket(p[1]));
    int devnull = ::open("/dev/null", O_WRONLY);  // a character device, as klog or /dev/console
    CHECK(!is_connected_socket(devnull));
    CHECK(!is_connected_socket(-1));
    for (int fd : {sv[0], sv[1], lone, p[0], p[1], devnull}) ::close(fd);
}

// The loader's connection over TCP: closed by the peer, it still looks connected until a write is answered.
TEST(a_closed_loader_connection_is_seen_after_the_write) {
    const int l = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof a;
    REQUIRE(::bind(l, reinterpret_cast<sockaddr*>(&a), len) == 0 && ::listen(l, 1) == 0);
    REQUIRE(::getsockname(l, reinterpret_cast<sockaddr*>(&a), &len) == 0);
    enum Peer { Open, FinishedSending, Closed, ResetAfterwards, ResetDuringTheLook };
    for (Peer peer : {Open, FinishedSending, Closed, ResetAfterwards, ResetDuringTheLook}) {
        const int loader = ::socket(AF_INET, SOCK_STREAM, 0);
        REQUIRE(::connect(loader, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
        const int out = ::accept(l, nullptr, nullptr);
        if (peer == FinishedSending || peer == ResetDuringTheLook) ::shutdown(loader, SHUT_WR);  // sent the payload and reads on
        if (peer == Closed) ::close(loader);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(is_connected_socket(out));  // not enough on its own
        CHECK_EQ(::send(out, "x", 1, MSG_NOSIGNAL), 1);
        auto reset = [loader] {
            const linger now{1, 0};
            ::setsockopt(loader, SOL_SOCKET, SO_LINGER, &now, sizeof now);
            ::close(loader);
        };
        std::thread later;
        if (peer == ResetAfterwards) {  // the answer to the write came before the look
            reset();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        } else if (peer == ResetDuringTheLook) {
            later = std::thread([reset] {
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                reset();
            });
        }
        const bool gone = peer != Open && peer != FinishedSending;
        CHECK_EQ(peer_closed_after_write(out), gone);
        if (later.joinable()) later.join();
        CHECK_EQ(is_connected_socket(out), !gone);
        ::close(out);
        if (!gone) ::close(loader);
    }
    ::close(l);
}
