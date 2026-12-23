// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/disk_space.hpp"

#include <cerrno>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

#include <nova/protocol/envelope.hpp>

namespace nova::hen {

namespace {
constexpr std::uint64_t kMaxBytes = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
}  // namespace

std::optional<DiskBytes> disk_bytes(const DiskStat& s) {
    const std::uint64_t free = s.available_blocks > 0 ? static_cast<std::uint64_t>(s.available_blocks) : 0;
    if (s.block_size == 0 || s.blocks == 0 || free > s.blocks || s.blocks > kMaxBytes / s.block_size) return std::nullopt;
    return DiskBytes{free * s.block_size, s.blocks * s.block_size};
}

std::string disk_place(const std::string& disk) {
    if (!nova::protocol::is_valid_disk_name(disk)) return {};
    if (disk == "internal") return "/user";
    if (disk == "external") return "/mnt/ext0";
    return "/mnt/" + disk;  // usb0..usb7
}

Outcome<Json> disk_space_result(const std::string& disk, const std::string& place, int err, const DiskStat& s) {
    using R = Outcome<Json>;
    // ENOENT: the place itself does not exist, so nothing is mounted there. Every console has its internal disk.
    if (disk != "internal" && (err == ENOENT || (err == 0 && s.mounted_on != place))) return R::ok({{"disk", disk}, {"available", false}});
    if (err != 0) return R::unavailable("the disk could not be read (errno " + std::to_string(err) + ")");
    if (s.mounted_on != place) return R::unavailable("the disk is not where it is expected");
    const auto b = disk_bytes(s);
    if (!b) return R::unavailable("the system gave impossible numbers for the disk");
    return R::ok({{"disk", disk}, {"available", true}, {"free_bytes", b->free}, {"total_bytes", b->total}});
}

struct DiskSpaceService::Slot {
    std::mutex mu;  // guards everything below
    bool reading = false;
    std::uint64_t finished = 0;  // reads; the last one gave `err` and `stat`
    int err = 0;
    DiskStat stat;

    void finish(int e, DiskStat s) {
        reading = false;
        ++finished;
        err = e;
        stat = std::move(s);
    }
};

DiskSpaceService::DiskSpaceService(std::shared_ptr<IDisksProvider> provider, bool enabled, Logger& log,
                                   std::chrono::milliseconds max_wait)
    : provider_(std::move(provider)), enabled_(enabled), log_(log), max_wait_(max_wait) {
    for (auto name : nova::protocol::kDiskNames) slots_.emplace(name, std::make_shared<Slot>());
}

ProviderSupport DiskSpaceService::support() const {
    if (!provider_) return {false, false, {"no disks provider on this platform"}};
    if (!enabled_) return {false, false, {"off by default: set features.disk_space to true in the config (draft 1.2, needs hardware test)"}};
    return provider_->support();
}

DiskSpaceService::Request DiskSpaceService::begin(const std::string& disk) {
    const auto slot = slots_.at(disk);
    std::lock_guard<std::mutex> lk(slot->mu);
    const Request r{disk, slot->finished, std::chrono::steady_clock::now() + max_wait_};
    if (slot->reading) return r;
    slot->reading = true;
    try {
        // Detached and holding only shared state: a call that never returns blocks no shutdown and touches nothing freed.
        std::thread([provider = provider_, slot, place = disk_place(disk)] {
            int err = EIO;
            DiskStat stat;
            try {
                err = provider->stat_place(place, stat);
            } catch (...) {  // nothing may leave a thread: it would end NOVA
            }
            std::lock_guard<std::mutex> l(slot->mu);
            slot->finish(err, std::move(stat));
        }).detach();
    } catch (const std::exception&) {
        slot->finish(EAGAIN, {});  // no thread could start
    }
    return r;
}

std::optional<Outcome<Json>> DiskSpaceService::poll(const Request& r) const {
    Slot& slot = *slots_.at(r.disk);
    int err;
    DiskStat stat;
    {
        std::lock_guard<std::mutex> lk(slot.mu);
        if (slot.finished == r.seen) {
            if (std::chrono::steady_clock::now() < r.until) return std::nullopt;
            return Outcome<Json>::unavailable("the disk does not answer");
        }
        err = slot.err;
        stat = slot.stat;
    }
    const std::string place = disk_place(r.disk);
    // Every console has this one: missing, its place is wrong here, and the log says what to look at.
    if (r.disk == "internal" && (err != 0 || stat.mounted_on != place))
        log_.log(LogLevel::Warn, "disk_space", "internal disk: " + (err ? "errno " + std::to_string(err)
                                                                        : "the file system there is mounted at " + nova::protocol::display_safe(stat.mounted_on)));
    return disk_space_result(r.disk, place, err, stat);
}

}  // namespace nova::hen
