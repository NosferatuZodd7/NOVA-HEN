// SPDX-License-Identifier: GPL-3.0-or-later
// Recovery of NOVA-owned configuration: last-known-good copies and
// unclean-shutdown detection (NOVA's own run marker plus the provider).
#pragma once

#include <cstdint>
#include <string>

#include "nova_hen/core/clock.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class RecoveryService {
public:
    RecoveryService(std::string data_dir, IRecoveryProvider& provider, const IClock& clock);
    // Call once at start-up. True when the previous run did not shut down cleanly. A run that a restart of the
    // machine ended (its marker names an earlier boot) is not unclean: on a console a restart is the only stop.
    bool begin_run();
    bool previous_run_ended_by_restart() const { return ended_by_restart_; }
    void end_run();  // clean shutdown
    Status save_last_good(const std::string& file_name);  // file inside data dir
    Status restore_last_good(const std::string& file_name);
    bool safe_mode() const { return safe_mode_; }

private:
    std::string dir_;
    IRecoveryProvider& provider_;
    const IClock& clock_;
    bool safe_mode_ = false;
    bool ended_by_restart_ = false;
};

}  // namespace nova::hen
