// SPDX-License-Identifier: GPL-3.0-or-later
// Logging, config (validation + migration), event bus, fs helpers, compatibility.
#include <unistd.h>

#include <filesystem>

#include "nova_hen/common/compatibility.hpp"
#include "nova_hen/common/config.hpp"
#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/common/fs.hpp"
#include "nova_hen/common/logging.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nlohmann::json;

TEST(redaction_masks_secrets) {
    std::string r = redact(R"({"device_secret":"abc","proof":"zz","note":"fine"} token=xyz)");
    CHECK(r.find("abc") == std::string::npos);
    CHECK(r.find("zz\"") == std::string::npos);
    CHECK(r.find("xyz") == std::string::npos);
    CHECK(r.find("fine") != std::string::npos);
    CHECK(redact(std::string(64, 'a')).find("aaaa") == std::string::npos);
}

TEST(logger_levels_ring_and_rotation) {
    nht::TempDir d;
    ManualClock clock;
    Logger::Options o;
    o.file_path = d.path + "/logs/nova.log";
    o.max_file_bytes = 200;
    o.max_files = 2;
    o.min_level = LogLevel::Info;
    Logger log(o, clock);
    log.log(LogLevel::Debug, "t", "hidden");
    for (int i = 0; i < 20; ++i) log.log(LogLevel::Info, "comp", "message number " + std::to_string(i), "corr-1");
    auto recs = log.recent(0, 100, LogLevel::Trace);
    CHECK_EQ(recs.size(), 20u);
    CHECK_EQ(recs[0].component, "comp");
    CHECK_EQ(recs[0].correlation_id, "corr-1");
    CHECK(std::filesystem::exists(o.file_path + ".1"));
    CHECK(std::filesystem::exists(o.file_path + ".2"));
    CHECK(!std::filesystem::exists(o.file_path + ".3"));
    CHECK(std::filesystem::file_size(o.file_path) <= 200);
    CHECK_EQ(log.recent(recs[18].seq, 10, LogLevel::Trace).size(), 1u);
}

TEST(config_defaults_are_safe) {
    Config c;
    CHECK_EQ(c.bind_address(), "127.0.0.1");
    CHECK(!c.bridge.lan_enabled);
    CHECK_EQ(c.bridge.port, 7710);
}

TEST(config_invalid_values_fall_back) {
    auto p = parse_config({{"schema_version", 2},
                           {"bridge", {{"port", 80}, {"lan_enabled", "yes"}, {"lan_bind_address", "not-an-ip"},
                                       {"max_connections", 4}}},  // PROTOCOL.md 1: at least 8
                           {"security", {{"session_ttl_s", 999999}}},
                           {"mystery", 1}});
    CHECK_EQ(p.config.bridge.port, 7710);
    CHECK(!p.config.bridge.lan_enabled);
    CHECK_EQ(p.config.bridge.lan_bind_address, "0.0.0.0");
    CHECK_EQ(p.config.bridge.max_connections, 8);
    CHECK_EQ(p.config.security.session_ttl_s, 3600);
    CHECK(p.warnings.size() >= 6);
    // PROTOCOL.md 1: the connection limit is 8..64.
    CHECK_EQ(parse_config({{"schema_version", 2}, {"bridge", {{"max_connections", 64}}}}).config.bridge.max_connections, 64);
    CHECK_EQ(parse_config({{"schema_version", 2}, {"bridge", {{"max_connections", 65}}}}).config.bridge.max_connections, 8);
}

TEST(config_migrates_v1) {
    auto p = parse_config({{"port", 7800}, {"lan", true}, {"log_level", "debug"}});
    CHECK(p.migrated);
    CHECK_EQ(p.config.schema_version, 2);
    CHECK_EQ(p.config.bridge.port, 7800);
    CHECK(p.config.bridge.lan_enabled);
    CHECK_EQ(p.config.logging.level, "debug");
}

TEST(config_store_writes_defaults_and_migrated_file) {
    nht::TempDir d;
    ConfigStore s(d.path + "/config.json");
    auto r = s.load();
    REQUIRE(r.is_ok());
    CHECK(std::filesystem::exists(d.path + "/config.json"));
    CHECK(write_file_atomic(d.path + "/config.json", R"({"port": 7801})").is_ok());
    r = s.load();
    REQUIRE(r.is_ok());
    CHECK(r.value().migrated);
    auto text = read_file(d.path + "/config.json");
    CHECK(json::parse(text.value())["schema_version"] == 2);
    CHECK(write_file_atomic(d.path + "/config.json", "{not json").is_ok());
    CHECK(s.load().code() == OutcomeCode::Unavailable);
}

TEST(strict_config_rejects_bad_values) {
    json j = config_to_json(Config{});
    CHECK(parse_config_strict(j).is_ok());
    j["logging"]["level"] = "loud";
    CHECK(!parse_config_strict(j).is_ok());
}

TEST(event_bus_patterns) {
    EventBus bus;
    int jobs = 0, all = 0, exact = 0;
    bus.subscribe("job.*", [&](const BusEvent&) { ++jobs; });
    int id = bus.subscribe("*", [&](const BusEvent&) { ++all; });
    bus.subscribe("game.started", [&](const BusEvent&) { ++exact; });
    bus.publish(BusEvent{"job.started"});
    bus.publish(BusEvent{"game.started"});
    bus.unsubscribe(id);
    bus.publish(BusEvent{"job.failed"});
    CHECK_EQ(jobs, 2);
    CHECK_EQ(all, 2);
    CHECK_EQ(exact, 1);
}

TEST(safe_paths) {
    CHECK(is_safe_relative_path("a/b.txt"));
    CHECK(!is_safe_relative_path("../x"));
    CHECK(!is_safe_relative_path("a/../../x"));
    CHECK(!is_safe_relative_path("/etc/passwd"));
    CHECK(!is_safe_relative_path(""));
    CHECK(is_within("/data/nova", "/data/nova/x/y"));
    CHECK(!is_within("/data/nova", "/data/nova2/x"));
    CHECK(!is_within("/data/nova", "/data/nova/../other"));
}

TEST(posix_fs_helpers) {
    nht::TempDir d;
    const std::string base = d.path + "/a/b/c";
    CHECK(make_dirs(base).is_ok());
    CHECK(make_dirs(base).is_ok());  // idempotent
    CHECK(write_file_atomic(base + "/f.txt", "hello").is_ok());
    CHECK(is_regular_file(base + "/f.txt"));
    CHECK_EQ(file_size(base + "/f.txt").value(), 5u);
    CHECK(copy_file(base + "/f.txt", base + "/g.txt").is_ok());
    CHECK_EQ(read_file(base + "/g.txt").value(), "hello");
    CHECK_EQ(list_dir(base).value().size(), 2u);
    CHECK(rename_path(base + "/g.txt", base + "/h.txt").is_ok());
    CHECK(!path_exists(base + "/g.txt"));
    // A symlink inside a tree is removed, its target is not followed.
    CHECK(write_file_atomic(d.path + "/outside.txt", "keep").is_ok());
    CHECK(::symlink((d.path + "/outside.txt").c_str(), (base + "/link").c_str()) == 0);
    CHECK(!is_regular_file(base + "/link"));
    CHECK(remove_tree(d.path + "/a").is_ok());
    CHECK(!path_exists(d.path + "/a"));
    CHECK_EQ(read_file(d.path + "/outside.txt").value(), "keep");
    CHECK(remove_tree(d.path + "/absent").is_ok());
    CHECK_EQ(parent_dir("/x/y/z"), "/x/y");
    CHECK_EQ(parent_dir("/x"), "/");
    CHECK_EQ(parent_dir("x"), "");
}

TEST(compatibility_host_is_simulated) {
    nht::Env env;
    REQUIRE(env.rt != nullptr);
    auto r = detect_compatibility(*env.rt->platform().info, *env.rt->platform().hen);
    CHECK_EQ(r.platform, "host");
    CHECK_EQ(r.target, "host-simulated");
    CHECK_EQ(r.validation, "simulated");
    CHECK_EQ(r.provider.id, "host-sim");
    CHECK(r.provider.simulated);
}

NHT_MAIN()
