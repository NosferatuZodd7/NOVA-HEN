// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/updates.hpp"

#include <set>

#include <nova/protocol/crypto.hpp>

#include "nova_hen/common/fs.hpp"

using nlohmann::json;

namespace nova::hen {

namespace {
constexpr std::size_t kMaxFiles = 256;
constexpr std::uint64_t kMaxFileBytes = 64ull << 20;

// ^[0-9]+\.[0-9]+\.[0-9]+([-+][0-9A-Za-z.\-]+)?$ without a regex engine.
bool is_version(const std::string& v) {
    std::size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        const std::size_t from = i;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9') ++i;
        if (i == from || (part < 2 && (i >= v.size() || v[i++] != '.'))) return false;
    }
    if (i == v.size()) return true;
    if (v[i] != '-' && v[i] != '+') return false;
    if (++i == v.size()) return false;
    for (; i < v.size(); ++i) {
        const char c = v[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' || c == '-')) return false;
    }
    return true;
}

Outcome<std::string> sha256_file(const std::string& path) {
    auto data = read_file(path);
    if (!data) return Outcome<std::string>::from(data);
    return Outcome<std::string>::ok(nova::protocol::to_hex(nova::protocol::sha256(data.value())));
}
}  // namespace

UpdateStager::UpdateStager(std::string data_dir, IUpdateProvider& provider, EventBus& bus)
    : dir_(std::move(data_dir) + "/updates"), provider_(provider), bus_(bus) {}

Outcome<json> UpdateStager::stage(const std::string& package, JobContext* ctx) {
    using R = Outcome<json>;
    auto progress = [&](double p, const char* phase) {
        if (ctx) ctx->progress(p, phase);
    };
    if (!is_safe_relative_path(package) || package.find('/') != std::string::npos)
        return R::denied("package name rejected");
    const std::string src = dir_ + "/inbox/" + package;
    auto mtext = read_file(src + "/manifest.json");
    if (!mtext) return R::unavailable("package has no manifest.json");

    // 1. manifest
    progress(0.1, "verify-manifest");
    json m = json::parse(mtext.value(), nullptr, false);
    if (!m.is_object() || m.value("name", "") != "nova-hen" || !m.value("version", json()).is_string() ||
        !is_version(m["version"].get<std::string>()) || !m.value("files", json()).is_array() ||
        m["files"].empty() || m["files"].size() > kMaxFiles)
        return R::backend_error("manifest invalid");
    std::set<std::string> seen;
    for (const json& f : m["files"]) {
        if (!f.is_object() || !f.value("path", json()).is_string() || !f.value("sha256", json()).is_string() ||
            !nova::protocol::is_lower_hex(f["sha256"].get<std::string>(), 64))
            return R::backend_error("manifest file entry invalid");
        const std::string p = f["path"];
        if (!is_safe_relative_path(p) || p == "manifest.json" || !seen.insert(p).second)
            return R::backend_error("manifest path rejected: " + p);
    }

    // 2. copy into a private staging dir, then verify the copies (not the source)
    const std::string version = m["version"];
    const std::string staging = dir_ + "/.staging-" + version;
    (void)remove_tree(staging);
    auto fail = [&](const std::string& why) {
        (void)remove_tree(staging);
        return R::backend_error(why);
    };
    std::size_t i = 0;
    for (const json& f : m["files"]) {
        if (ctx && ctx->cancelled()) return fail("cancelled");
        const std::string rel = f["path"];
        const std::string from = src + "/" + rel;
        const std::string to = staging + "/" + rel;
        if (!is_regular_file(from)) return fail("missing or non-regular file: " + rel);  // symlinks rejected
        const std::uint64_t size = file_size(from).value();
        if (size > kMaxFileBytes) return fail("file too large: " + rel);
        if (f.contains("size") && (!f["size"].is_number_unsigned() || f["size"].get<std::uint64_t>() != size))
            return fail("size mismatch: " + rel);
        if (!make_dirs(parent_dir(to)) || !copy_file(from, to)) return fail("copy failed: " + rel);
        auto digest = sha256_file(to);
        if (!digest || digest.value() != f["sha256"].get<std::string>()) return fail("sha256 mismatch: " + rel);
        progress(0.1 + 0.7 * static_cast<double>(++i) / static_cast<double>(m["files"].size()), "verify-files");
    }
    if (!write_file_atomic(staging + "/manifest.json", m.dump(2))) return fail("cannot write staged manifest");

    // 3. atomic switch, keeping the previous version
    progress(0.9, "activate");
    const std::string current = dir_ + "/current";
    const std::string previous = dir_ + "/previous";
    if (path_exists(current)) {
        (void)remove_tree(previous);
        Status kept = rename_path(current, previous);
        if (!kept) return fail("cannot keep previous version: " + kept.message());
    }
    Status switched = rename_path(staging, current);
    if (!switched) {
        if (path_exists(previous)) (void)rename_path(previous, current);
        return fail("atomic rename failed: " + switched.message());
    }
    Status act = provider_.request_activation();
    json result = {{"version", version},
                   {"files", m["files"].size()},
                   {"activation", act ? "requested" : std::string("pending: ") + to_string(act.code())}};
    bus_.publish(BusEvent{"update.completed", result});
    return R::ok(result);
}

Status UpdateStager::rollback() {
    const std::string current = dir_ + "/current";
    const std::string previous = dir_ + "/previous";
    if (!path_exists(previous)) return Status::unavailable("no previous version kept");
    const std::string failed = dir_ + "/.rolled-back";
    (void)remove_tree(failed);
    if (path_exists(current)) {
        Status moved = rename_path(current, failed);
        if (!moved) return moved;
    }
    return rename_path(previous, current);
}

}  // namespace nova::hen
