// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/disk_space.hpp"

#include <cerrno>
#include <limits>
#include <optional>
#include <thread>
#include <utility>

#include <nova/protocol/envelope.hpp>

namespace nova::hen {

namespace {
constexpr std::uint64_t kMaxBytes = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
}  // namespace

std::string disk_place(const std::string& disk) {
    if (!nova::protocol::is_valid_disk_name(disk)) return {};
    if (disk == "internal") return "/user";
    if (disk == "external") return "/mnt/ext0";
    return "/mnt/" + disk;  // usb0..usb7
}

Outcome<Json> disk_space_result(const std::string& disk, const std::string& place, int err, const DiskStat& s) {
    using R = Outcome<Json>;
    // ENOENT: the place itself does not exist, so nothing is mounted there.
    if (err == ENOENT || (err == 0 && s.mounted_on != place)) return R::ok({{"disk", disk}, {"available", false}});
    if (err != 0) return R::unavailable("the disk could not be read (errno " + std::to_string(err) + ")");
    const std::uint64_t free = s.available_blocks > 0 ? static_cast<std::uint64_t>(s.available_blocks) : 0;
    if (s.block_size == 0 || s.blocks == 0 || free > s.blocks || s.blocks > kMaxBytes / s.block_size)
        return R::unavailable("the system gave impossible numbers for the disk");
    return R::ok({{"disk", disk}, {"available", true}, {"free_bytes", free * s.block_size}, {"total_bytes", s.blocks * s.block_size}});
}

DiskSpaceService::DiskSpaceService(std::shared_ptr<IDisksProvider> provider, bool enabled, Logger& log,
                                   std::chrono::milliseconds max_wait)
    : provider_(std::move(provider)), enabled_(enabled), log_(log), max_wait_(max_wait) {}

ProviderSupport DiskSpaceService::support() const {
    if (!provider_) return {false, false, {"no disks provider on this platform"}};
    if (!enabled_) return {false, false, {"off by default: set features.disk_space to true in the config (draft 1.2, needs hardware test)"}};
    return provider_->support();
}

Outcome<Json> DiskSpaceService::space(const std::string& disk) {
    using R = Outcome<Json>;
    using Answer = std::pair<int, DiskStat>;
    if (!support().supported) return R::unsupported();
    const std::string place = disk_place(disk);
    if (place.empty()) return R::not_found("unknown disk");
    const auto no_answer = [] { return R::unavailable("a disk does not answer"); };
    const auto until = std::chrono::steady_clock::now() + max_wait_;
    auto answer = std::make_shared<std::optional<Answer>>();  // guarded by slot_->mu
    std::unique_lock<std::mutex> lk(slot_->mu);
    if (slot_->busy && std::chrono::steady_clock::now() >= slot_->until) return no_answer();
    if (!slot_->cv.wait_until(lk, until, [this] { return !slot_->busy; })) return no_answer();
    slot_->busy = true;
    slot_->until = until;
    try {
        // Detached and holding only shared state: a call that never returns blocks no connection and no shutdown.
        std::thread([provider = provider_, slot = slot_, answer, place] {
            Answer a{EIO, {}};
            try {
                a.first = provider->stat_place(place, a.second);
            } catch (...) {  // nothing may leave a thread: it would end NOVA
                a.first = EIO;
            }
            std::lock_guard<std::mutex> l(slot->mu);
            *answer = std::move(a);
            slot->busy = false;
            slot->cv.notify_all();
        }).detach();
    } catch (const std::exception&) {
        slot_->busy = false;
        slot_->cv.notify_all();
        return R::unavailable("no thread could start");
    }
    if (!slot_->cv.wait_until(lk, until, [&] { return answer->has_value(); })) return no_answer();
    const auto& [err, stat] = **answer;
    lk.unlock();
    // Every console has this one: missing, its place is wrong here, and the log says what to look at.
    if (disk == "internal" && (err != 0 || stat.mounted_on != place))
        log_.log(LogLevel::Warn, "disk_space", "internal disk: " + (err ? "errno " + std::to_string(err)
                                                                        : "the file system there is mounted at " + nova::protocol::display_safe(stat.mounted_on)));
    return disk_space_result(disk, place, err, stat);
}

}  // namespace nova::hen
