// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10.6): free and total bytes of a fixed list of disks. A client names a disk;
// only this file knows its place. Read-only, off unless config features.disk_space.
#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>

#include "nova_hen/common/logging.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

// The absolute path a disk is mounted at; empty for a name outside nova::protocol::kDiskNames.
std::string disk_place(const std::string& disk);

// The storage.getSpace result for one statfs(`place`) call: `err` is 0 or its errno. The numbers count only when the
// file system that answered is mounted exactly at `place`: with no disk there, statfs() answers for the parent's.
Outcome<Json> disk_space_result(const std::string& disk, const std::string& place, int err, const DiskStat& s);

class DiskSpaceService {
public:
    DiskSpaceService(std::shared_ptr<IDisksProvider> provider, bool enabled, Logger& log,
                     std::chrono::milliseconds max_wait = std::chrono::seconds(2));
    ProviderSupport support() const;
    // One read at a time; returns within `max_wait`, whatever the drive does. `disk` is one of kDiskNames.
    Outcome<Json> space(const std::string& disk);

private:
    struct Slot {
        std::mutex mu;
        std::condition_variable cv;
        bool busy = false;
        std::chrono::steady_clock::time_point until;  // of the read in progress; past it, the drive does not answer
    };
    std::shared_ptr<IDisksProvider> provider_;
    bool enabled_;
    Logger& log_;
    std::chrono::milliseconds max_wait_;
    std::shared_ptr<Slot> slot_ = std::make_shared<Slot>();
};

}  // namespace nova::hen
