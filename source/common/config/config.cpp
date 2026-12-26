// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/config.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/common/logging.hpp"

using nlohmann::json;

namespace nova::hen {

json config_to_json(const Config& c) {
    return {{"schema_version", c.schema_version},
            {"bridge",
             {{"port", c.bridge.port},
              {"lan_enabled", c.bridge.lan_enabled},
              {"lan_bind_address", c.bridge.lan_bind_address},
              {"max_connections", c.bridge.max_connections}}},
            {"logging",
             {{"level", c.logging.level}, {"max_file_bytes", c.logging.max_file_bytes}, {"max_files", c.logging.max_files}}},
            {"security",
             {{"pairing_ttl_s", c.security.pairing_ttl_s},
              {"pairing_max_attempts", c.security.pairing_max_attempts},
              {"session_ttl_s", c.security.session_ttl_s}}},
            {"plugins", {{"autoload", c.plugins.autoload}, {"quarantine_after_failures", c.plugins.quarantine_after_failures}}},
            {"telemetry", {{"poll_interval_ms", c.telemetry.poll_interval_ms}}},
            {"features", {{"notify", c.features.notify}, {"screen_approval", c.features.screen_approval}, {"files", c.features.files}, {"discovery", c.features.discovery}, {"disk_space", c.features.disk_space}, {"remote_play", c.features.remote_play}}}};
}

namespace {

// v1 (flat, NOVA 0.0.x drafts): {"port", "lan", "log_level"}. v2 nests by area.
json migrate(json j, ConfigParse& out) {
    int v = j.contains("schema_version") && j["schema_version"].is_number_integer() ? j["schema_version"].get<int>() : 1;
    if (v == 1) {
        json n = {{"schema_version", 2}};
        if (j.contains("port")) n["bridge"]["port"] = j["port"];
        if (j.contains("lan")) n["bridge"]["lan_enabled"] = j["lan"];
        if (j.contains("log_level")) n["logging"]["level"] = j["log_level"];
        out.migrated = true;
        out.warnings.push_back("migrated config from schema 1 to 2");
        return n;
    }
    if (v != kConfigSchemaVersion)
        out.warnings.push_back("unknown config schema " + std::to_string(v) + "; reading known keys only");
    return j;
}

struct Reader {
    const json& root;
    std::vector<std::string>& warnings;
    bool ok = true;

    const json* find(const char* sect, const char* key) {
        if (!root.contains(sect)) return nullptr;
        const json& s = root[sect];
        if (!s.is_object() || !s.contains(key)) return nullptr;
        return &s[key];
    }
    void bad(const char* sect, const char* key) {
        ok = false;
        warnings.push_back(std::string("invalid ") + sect + "." + key + "; using default");
    }
    void int_in(const char* sect, const char* key, int& dst, int lo, int hi) {
        if (const json* v = find(sect, key)) {
            if (v->is_number_integer() && v->get<long long>() >= lo && v->get<long long>() <= hi) dst = v->get<int>();
            else bad(sect, key);
        }
    }
    void boolean(const char* sect, const char* key, bool& dst) {
        if (const json* v = find(sect, key)) {
            if (v->is_boolean()) dst = v->get<bool>();
            else bad(sect, key);
        }
    }
    template <class Pred>
    void string_if(const char* sect, const char* key, std::string& dst, Pred pred) {
        if (const json* v = find(sect, key)) {
            if (v->is_string() && pred(v->get<std::string>())) dst = v->get<std::string>();
            else bad(sect, key);
        }
    }
};

bool is_ipv4(const std::string& s) {
    in_addr a{};
    return inet_pton(AF_INET, s.c_str(), &a) == 1;
}

ConfigParse read(const json& input) {
    ConfigParse out;
    if (!input.is_object()) {
        out.warnings.push_back("config is not an object; using defaults");
        return out;
    }
    json j = migrate(input, out);
    Reader r{j, out.warnings};
    Config& c = out.config;
    r.int_in("bridge", "port", c.bridge.port, 1024, 65535);
    r.boolean("bridge", "lan_enabled", c.bridge.lan_enabled);
    r.string_if("bridge", "lan_bind_address", c.bridge.lan_bind_address, is_ipv4);
    r.int_in("bridge", "max_connections", c.bridge.max_connections, 8, 64);  // PROTOCOL.md 1: 8..64
    r.string_if("logging", "level", c.logging.level, [](const std::string& s) { return parse_log_level(s).has_value(); });
    r.int_in("logging", "max_file_bytes", c.logging.max_file_bytes, 16 * 1024, 64 << 20);
    r.int_in("logging", "max_files", c.logging.max_files, 0, 20);
    r.int_in("security", "pairing_ttl_s", c.security.pairing_ttl_s, 30, 300);
    r.int_in("security", "pairing_max_attempts", c.security.pairing_max_attempts, 1, 5);
    r.int_in("security", "session_ttl_s", c.security.session_ttl_s, 60, 86400);
    r.boolean("plugins", "autoload", c.plugins.autoload);
    r.int_in("plugins", "quarantine_after_failures", c.plugins.quarantine_after_failures, 1, 20);
    r.int_in("telemetry", "poll_interval_ms", c.telemetry.poll_interval_ms, 100, 60000);
    r.boolean("features", "notify", c.features.notify);
    r.boolean("features", "screen_approval", c.features.screen_approval);
    r.boolean("features", "files", c.features.files);
    r.boolean("features", "discovery", c.features.discovery);
    r.boolean("features", "disk_space", c.features.disk_space);
    r.boolean("features", "remote_play", c.features.remote_play);
    for (auto it = j.begin(); it != j.end(); ++it)
        if (it.key() != "schema_version" && !config_to_json(Config{}).contains(it.key()))
            out.warnings.push_back("unknown config key '" + it.key() + "' ignored");
    c.schema_version = kConfigSchemaVersion;
    return out;
}

}  // namespace

ConfigParse parse_config(json j) { return read(j); }

Outcome<Config> parse_config_strict(const json& j) {
    ConfigParse p = read(j);
    if (p.migrated || !p.warnings.empty())
        return Outcome<Config>::fail(OutcomeCode::BackendError, p.warnings.empty() ? "not current schema" : p.warnings.front());
    return Outcome<Config>::ok(p.config);
}

ConfigStore::ConfigStore(std::string path) : path_(std::move(path)) {}

Outcome<ConfigParse> ConfigStore::load() {
    auto text = read_file(path_);
    ConfigParse parsed;
    if (!text) {
        // first start: defaults are written below, nothing to warn about
    } else {
        json j = json::parse(text.value(), nullptr, false);
        if (j.is_discarded()) return Outcome<ConfigParse>::unavailable("config file is not valid JSON");
        parsed = parse_config(std::move(j));
    }
    if (!text || parsed.migrated) {
        Status s = write_file_atomic(path_, config_to_json(parsed.config).dump(2) + "\n");
        if (!s) return Outcome<ConfigParse>::from(s);
    }
    std::lock_guard<std::mutex> lk(mu_);
    current_ = parsed.config;
    return Outcome<ConfigParse>::ok(parsed);
}

Config ConfigStore::get() const {
    std::lock_guard<std::mutex> lk(mu_);
    return current_;
}

Status ConfigStore::save(const Config& c) {
    std::lock_guard<std::mutex> lk(mu_);
    Status s = write_file_atomic(path_, config_to_json(c).dump(2) + "\n");
    if (s) current_ = c;
    return s;
}

}  // namespace nova::hen
