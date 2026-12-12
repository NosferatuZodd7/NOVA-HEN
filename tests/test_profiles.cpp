// SPDX-License-Identifier: GPL-3.0-or-later
// Transactional profile apply: snapshot, validation, rollback on hook failure.
#include "nova_hen/common/bounds.hpp"
#include "nova_hen/common/fs.hpp"
#include "nova_hen/common/profiles.hpp"
#include "nova_hen_test.hpp"
#include "test_support.hpp"

using namespace nova::hen;
using nlohmann::json;

namespace {
void write_profile(const std::string& dir, const std::string& id, json settings) {
    (void)write_file_atomic(dir + "/" + id + ".json", json{{"id", id}, {"name", id}, {"settings", settings}}.dump());
}
}  // namespace

TEST(apply_and_reset) {
    nht::TempDir d;
    ConfigStore store(d.path + "/config.json");
    REQUIRE(store.load().is_ok());
    write_profile(d.path + "/profiles", "debugging", {{"logging", {{"level", "debug"}}}});
    std::string applied_level;
    ProfileManager pm(store, d.path + "/profiles", [&](const Config& c) {
        applied_level = c.logging.level;
        return ok_status();
    });
    REQUIRE(pm.load().is_ok());
    CHECK_EQ(pm.list().size(), 2u);
    CHECK(pm.apply("debugging").is_ok());
    CHECK_EQ(store.get().logging.level, "debug");
    CHECK_EQ(applied_level, "debug");
    CHECK_EQ(pm.active(), "debugging");
    CHECK(pm.reset().is_ok());
    CHECK_EQ(store.get().logging.level, "info");
    CHECK(!pm.apply("missing").is_ok());
}

TEST(rollback_when_hook_fails) {
    nht::TempDir d;
    ConfigStore store(d.path + "/config.json");
    REQUIRE(store.load().is_ok());
    write_profile(d.path + "/profiles", "quiet", {{"logging", {{"level", "error"}}}});
    int calls = 0;
    ProfileManager pm(store, d.path + "/profiles", [&](const Config& c) {
        ++calls;
        return c.logging.level == "error" ? Status::backend_error("simulated apply failure") : ok_status();
    });
    REQUIRE(pm.load().is_ok());
    Status s = pm.apply("quiet");
    CHECK(!s.is_ok());
    CHECK(s.message().find("previous config restored") != std::string::npos);
    CHECK_EQ(store.get().logging.level, "info");
    auto on_disk = json::parse(read_file(d.path + "/config.json").value());
    CHECK_EQ(on_disk["logging"]["level"], "info");
    CHECK_EQ(calls, 2);  // failed apply + re-apply of the snapshot
    CHECK_EQ(pm.active(), "default");
}

TEST(profiles_cannot_touch_security_or_bridge) {
    std::string why;
    CHECK(!ProfileManager::settings_allowed({{"bridge", {{"lan_enabled", true}}}}, &why));
    CHECK(!ProfileManager::settings_allowed({{"security", {{"session_ttl_s", 86400}}}}, &why));
    CHECK(!ProfileManager::settings_allowed({{"logging", {{"max_files", 0}}}}, &why));
    CHECK(ProfileManager::settings_allowed({{"telemetry", {{"poll_interval_ms", 500}}}}, &why));
    nht::TempDir d;
    ConfigStore store(d.path + "/config.json");
    REQUIRE(store.load().is_ok());
    write_profile(d.path + "/profiles", "evil", {{"bridge", {{"lan_enabled", true}}}});
    ProfileManager pm(store, d.path + "/profiles", nullptr);
    REQUIRE(pm.load().is_ok());
    CHECK(!pm.get("evil").is_ok());  // rejected at load time
}

TEST(invalid_value_is_rejected_before_writing) {
    nht::TempDir d;
    ConfigStore store(d.path + "/config.json");
    REQUIRE(store.load().is_ok());
    write_profile(d.path + "/profiles", "bad", {{"telemetry", {{"poll_interval_ms", 1}}}});
    ProfileManager pm(store, d.path + "/profiles", nullptr);
    REQUIRE(pm.load().is_ok());
    CHECK(!pm.apply("bad").is_ok());
    CHECK_EQ(store.get().telemetry.poll_interval_ms, 1000);
}

TEST(shipped_example_config_and_profiles_are_valid) {
    auto cfg = read_file(std::string(NOVA_HEN_SOURCE_DIR) + "/configs/nova-config.example.json");
    REQUIRE(cfg.is_ok());
    CHECK(parse_config_strict(json::parse(cfg.value())).is_ok());
    nht::TempDir d;
    ConfigStore store(d.path + "/config.json");
    REQUIRE(store.load().is_ok());
    ProfileManager pm(store, std::string(NOVA_HEN_SOURCE_DIR) + "/configs/profiles", nullptr);
    REQUIRE(pm.load().is_ok());
    CHECK(pm.get("debugging").is_ok());
    CHECK(pm.get("no-plugins").is_ok());
}

NHT_MAIN()

// PROTOCOL.md Appendix B: profiles.list holds at most 32 profiles of at most 2 KiB each.
TEST(profile_list_is_bounded) {
    nht::TempDir d;
    ConfigStore store(d.path + "/config.json");
    REQUIRE(store.load().is_ok());
    const std::string dir = d.path + "/profiles";
    REQUIRE(write_file_atomic(dir + "/a-big.json", json{{"id", "a-big"}, {"name", "big"}, {"description", std::string(3000, 'x')}}.dump()).is_ok());
    for (int i = 0; i < 40; ++i) write_profile(dir, "p" + std::to_string(100 + i), json::object());
    ProfileManager pm(store, dir, nullptr);
    REQUIRE(pm.load().is_ok());
    const auto list = pm.list();
    CHECK_EQ(list.size(), kMaxProfiles);
    for (const auto& p : list) {
        CHECK(p.id != "a-big");
        CHECK(fits_list_item({{"id", p.id}, {"name", p.name}, {"description", p.description}, {"settings", p.settings}, {"active", false}}));
    }
    CHECK_EQ(list.back().id, "p130");  // the default plus the first 31 by file name
}
