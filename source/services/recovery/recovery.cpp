// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/recovery.hpp"

#include <filesystem>

#include "nova_hen/common/fs.hpp"

namespace nova::hen {

RecoveryService::RecoveryService(std::string data_dir, IRecoveryProvider& provider)
    : dir_(std::move(data_dir)), provider_(provider) {}

bool RecoveryService::begin_run() {
    std::error_code ec;
    const std::string marker = dir_ + "/.running";
    bool unclean = std::filesystem::exists(marker, ec);
    auto prov = provider_.previous_shutdown_clean();
    if (prov && !prov.value()) unclean = true;
    (void)write_file_atomic(marker, "1");
    safe_mode_ = unclean;
    return unclean;
}

void RecoveryService::end_run() {
    std::error_code ec;
    std::filesystem::remove(dir_ + "/.running", ec);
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
