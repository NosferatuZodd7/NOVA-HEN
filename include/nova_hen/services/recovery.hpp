// SPDX-License-Identifier: GPL-3.0-or-later
// Recovery of NOVA-owned configuration: last-known-good copies and
// unclean-shutdown detection (NOVA's own run marker plus the provider).
#pragma once

#include <string>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class RecoveryService {
public:
    RecoveryService(std::string data_dir, IRecoveryProvider& provider);
    // Call once at start-up. True when the previous run did not shut down cleanly.
    bool begin_run();
    void end_run();  // clean shutdown
    Status save_last_good(const std::string& file_name);  // file inside data dir
    Status restore_last_good(const std::string& file_name);
    bool safe_mode() const { return safe_mode_; }

private:
    std::string dir_;
    IRecoveryProvider& provider_;
    bool safe_mode_ = false;
};

}  // namespace nova::hen
