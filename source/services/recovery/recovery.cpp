// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/recovery.hpp"

#include <cstdlib>
#include <string>

#include <nlohmann/json.hpp>

#include "nova_hen/common/fs.hpp"

namespace nova::hen {

namespace {
// Boot time estimated as wall clock minus the monotonic clock (time since boot). Clock corrections and time spent
// in rest mode (if the monotonic clock pauses there) move it; beyond this a marker counts as an earlier boot.
constexpr std::int64_t kSameBootToleranceMs = 60'000;
}  // namespace

RecoveryService::RecoveryService(std::string data_dir, IRecoveryProvider& provider, const IClock& clock)
    : dir_(std::move(data_dir)), provider_(provider), clock_(clock) {}

bool RecoveryService::begin_run() {
    const std::string marker = dir_ + "/.running";
    const std::int64_t boot_ms = clock_.wall_ms() - clock_.mono_ms();
    bool unclean = false;
    if (path_exists(marker)) {
        // A marker without a readable boot time (older versions wrote "1") counts as unclean, as before.
        auto text = read_file(marker);
        auto j = text ? nlohmann::json::parse(text.value(), nullptr, false) : nlohmann::json();
        const bool known = j.is_object() && j.value("boot_ms", nlohmann::json()).is_number_integer();
        ended_by_restart_ = known && std::llabs(j["boot_ms"].get<std::int64_t>() - boot_ms) > kSameBootToleranceMs;
        unclean = !ended_by_restart_;
    }
    auto prov = provider_.previous_shutdown_clean();
    if (prov && !prov.value()) unclean = true;
    (void)write_file_atomic(marker, nlohmann::json{{"boot_ms", boot_ms}}.dump());
    safe_mode_ = unclean;
    return unclean;
}

void RecoveryService::end_run() {
    (void)remove_tree(dir_ + "/.running");
}

Status RecoveryService::save_last_good(const std::string& file_name) {
    if (!is_safe_relative_path(file_name)) return Status::denied("bad file name");
    auto data = read_file(dir_ + "/" + file_name);
    if (!data) return Status::from(data);
    return write_file_atomic(dir_ + "/recovery/" + file_name + ".last-good", data.value());
}

Status RecoveryService::restore_last_good(const std::string& file_name) {
    if (!is_safe_relative_path(file_name)) return Status::denied("bad file name");
    auto data = read_file(dir_ + "/recovery/" + file_name + ".last-good");
    if (!data) return Status::unavailable("no last-good copy of " + file_name);
    return write_file_atomic(dir_ + "/" + file_name, data.value());
}

}  // namespace nova::hen
