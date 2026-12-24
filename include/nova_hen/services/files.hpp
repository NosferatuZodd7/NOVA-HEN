// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10.1; not released, needs hardware test): read-only metadata of the
// roots a platform declares. Paths arrive already checked by nova::protocol::is_valid_files_path (lexical);
// on top of that every component is lstat()ed and a symbolic link is never followed, the result must equal
// its realpath(), the directory to list is opened with O_NOFOLLOW and must be the one checked, and hidden
// areas (NOVA's data, the kernel trees, the provider's list) are NOT_FOUND and left out of listings.
// Every call on a root's drive goes through DriveReads: on a drive that stops answering a request ends after
// `max_wait`, and its root is not available once probe() gets no answer either; it holds up no other root, no connection
// and no shutdown.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/platform/interfaces.hpp"
#include "nova_hen/services/drive_reads.hpp"

namespace nova::hen {

class FilesService {
public:
    // `provider` may be null (unsupported). `nova_dir` is always hidden: it holds the device secrets.
    // Looks at every root once, for at most `max_wait` in all.
    FilesService(std::shared_ptr<IFilesProvider> provider, std::string nova_dir, EventBus& bus,
                 std::chrono::milliseconds max_wait = std::chrono::seconds(2));
    ~FilesService();

    ProviderSupport support() const;
    // Re-checks every root; publishes files.roots_changed when one became available or unavailable, or its
    // free_bytes appeared, disappeared or moved by kFreeSpaceStep since the last event (PROTOCOL.md §10.1). A root whose
    // drive does not answer is unavailable; the others do not wait for it. Returns after `max_wait` at the latest.
    bool probe() { return look(true); }
    void start(std::int64_t poll_ms = 5000);  // probe() on a background thread (USB drives come and go)
    void stop();

    static constexpr std::uint64_t kFreeSpaceStep = 64ull << 20;
    nlohmann::json roots() const;  // {roots: [{id, available, writable:false, free_bytes?}]}
    // Asked again until it has the answer, never blocks; as bridge::RpcContext::later, and may outlive this.
    using Later = std::function<std::optional<Outcome<nlohmann::json>>()>;
    // `path` is "" for the root. NotFound: unknown root, missing, hidden, through a link or outside the root.
    Later list(const std::string& root, const std::string& path, std::size_t offset, std::size_t limit);
    Later stat(const std::string& root, const std::string& path);

private:
    struct Root {
        FileRoot def;
        bool available = false;
        std::optional<std::uint64_t> free, reported;  // now, and at the last event (or the start)
    };
    class Disk;  // the calls on a drive; shared with a read in progress, which may outlive this
    using Reads = DriveReads<nlohmann::json>;
    bool look(bool announce);
    Later read(const std::string& root, const std::string& what, std::function<Outcome<nlohmann::json>(const FileRoot&)> fn);

    std::shared_ptr<IFilesProvider> provider_;
    EventBus& bus_;
    std::shared_ptr<const Disk> disk_;
    Reads reads_;  // by root id
    mutable std::mutex mu_;
    std::vector<Root> roots_;  // only their state changes after the constructor
    std::thread poller_;
    std::condition_variable cv_;
    bool stopping_ = false;
};

}  // namespace nova::hen
