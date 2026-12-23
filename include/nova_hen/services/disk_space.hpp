// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10.6): free and total bytes of a fixed list of disks. A client names a disk;
// only this file knows its place. Read-only, off unless config features.disk_space.
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "nova_hen/common/logging.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

struct DiskBytes {
    std::uint64_t free = 0, total = 0;
};

// The only place where statfs() numbers become bytes, for every read of free space on a console. A negative count of
// free blocks (the system's reserve is in use) is 0. nullopt: the numbers overflow or contradict each other.
std::optional<DiskBytes> disk_bytes(const DiskStat& s);

// The absolute path a disk is mounted at; empty for a name outside nova::protocol::kDiskNames.
std::string disk_place(const std::string& disk);

// The storage.getSpace result for one statfs(`place`) call: `err` is 0 or its errno. The numbers count only when the
// file system that answered is mounted exactly at `place`: with no disk there, statfs() answers for the parent's.
Outcome<Json> disk_space_result(const std::string& disk, const std::string& place, int err, const DiskStat& s);

// Never blocks: a request starts a read, or joins the one its disk has, and is asked again until it has an answer.
// So a drive that never answers holds one thread (its read) and no connection, no other disk and no shutdown.
class DiskSpaceService {
public:
    struct Request {
        std::string disk;
        std::uint64_t seen = 0;  // the disk's finished reads when this one was made
        std::chrono::steady_clock::time_point until;
    };
    DiskSpaceService(std::shared_ptr<IDisksProvider> provider, bool enabled, Logger& log,
                     std::chrono::milliseconds max_wait = std::chrono::seconds(2));
    ProviderSupport support() const;
    // Only while support().supported; `disk` is one of kDiskNames.
    Request begin(const std::string& disk);
    // The answer, or Unavailable once `max_wait` has passed; nullopt: not yet.
    std::optional<Outcome<Json>> poll(const Request& r) const;

private:
    struct Slot;  // one per disk; shared with its read, which may outlive the service
    std::shared_ptr<IDisksProvider> provider_;
    bool enabled_;
    Logger& log_;
    std::chrono::milliseconds max_wait_;
    std::map<std::string, std::shared_ptr<Slot>> slots_;  // fixed after the constructor
};

}  // namespace nova::hen
