// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/updates.hpp"

#include <filesystem>
#include <regex>
#include <set>

#include <nova/protocol/crypto.hpp>

#include "nova_hen/common/fs.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace nova::hen {

namespace {
constexpr std::size_t kMaxFiles = 256;
constexpr std::uint64_t kMaxFileBytes = 64ull << 20;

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
    static const std::regex version_re(R"(^[0-9]+\.[0-9]+\.[0-9]+([-+][0-9A-Za-z.\-]+)?$)");
    if (!m.is_object() || m.value("name", "") != "nova-hen" || !m.value("version", json()).is_string() ||
        !std::regex_match(m["version"].get<std::string>(), version_re) || !m.value("files", json()).is_array() ||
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
    std::error_code ec;
    fs::remove_all(staging, ec);
    auto fail = [&](const std::string& why) {
        fs::remove_all(staging, ec);
        return R::backend_error(why);
    };
    std::size_t i = 0;
    for (const json& f : m["files"]) {
        if (ctx && ctx->cancelled()) return fail("cancelled");
        const std::string rel = f["path"];
        const fs::path from = fs::path(src) / rel;
        const fs::path to = fs::path(staging) / rel;
        if (fs::is_symlink(from, ec) || !fs::is_regular_file(from, ec)) return fail("missing or non-regular file: " + rel);
        if (fs::file_size(from, ec) > kMaxFileBytes) return fail("file too large: " + rel);
        if (f.contains("size") && (!f["size"].is_number_unsigned() || f["size"].get<std::uint64_t>() != fs::file_size(from, ec)))
            return fail("size mismatch: " + rel);
        fs::create_directories(to.parent_path(), ec);
        if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec)) return fail("copy failed: " + rel);
        auto digest = sha256_file(to.string());
        if (!digest || digest.value() != f["sha256"].get<std::string>()) return fail("sha256 mismatch: " + rel);
        progress(0.1 + 0.7 * static_cast<double>(++i) / static_cast<double>(m["files"].size()), "verify-files");
    }
    if (!write_file_atomic(staging + "/manifest.json", m.dump(2))) return fail("cannot write staged manifest");

    // 3. atomic switch, keeping the previous version
    progress(0.9, "activate");
    const std::string current = dir_ + "/current";
    const std::string previous = dir_ + "/previous";
    if (fs::exists(current, ec)) {
        fs::remove_all(previous, ec);
        fs::rename(current, previous, ec);
        if (ec) return fail("cannot keep previous version: " + ec.message());
    }
    fs::rename(staging, current, ec);
    if (ec) {
        std::error_code ec2;
        if (fs::exists(previous, ec2)) fs::rename(previous, current, ec2);
        return fail("atomic rename failed: " + ec.message());
    }
    Status act = provider_.request_activation();
    json result = {{"version", version},
                   {"files", m["files"].size()},
                   {"activation", act ? "requested" : std::string("pending: ") + to_string(act.code())}};
    bus_.publish(BusEvent{"update.completed", result});
    return R::ok(result);
}

Status UpdateStager::rollback() {
    std::error_code ec;
    const std::string current = dir_ + "/current";
    const std::string previous = dir_ + "/previous";
    if (!fs::exists(previous, ec)) return Status::unavailable("no previous version kept");
    const std::string failed = dir_ + "/.rolled-back";
    fs::remove_all(failed, ec);
    if (fs::exists(current, ec)) fs::rename(current, failed, ec);
    fs::rename(previous, current, ec);
    if (ec) return Status::backend_error("rollback rename failed: " + ec.message());
    return ok_status();
}

}  // namespace nova::hen
