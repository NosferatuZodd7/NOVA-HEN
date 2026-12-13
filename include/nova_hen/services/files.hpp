// SPDX-License-Identifier: GPL-3.0-or-later
// Draft 1.2 (nova-sdk PROTOCOL.md §10.1; not released, needs hardware test): read-only metadata of the
// roots a platform declares. Paths arrive already checked by nova::protocol::is_valid_files_path (lexical);
// on top of that every component is lstat()ed and a symbolic link is never followed, the result must equal
// its realpath(), the directory to list is opened with O_NOFOLLOW and must be the one checked, and hidden
// areas (NOVA's data, the kernel trees, the provider's list) are NOT_FOUND and left out of listings.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nova_hen/common/event_bus.hpp"
#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen {

class FilesService {
public:
    // `provider` may be null (unsupported). `nova_dir` is always hidden: it holds the device secrets.
    FilesService(IFilesProvider* provider, std::string nova_dir, EventBus& bus);
    ~FilesService();

    ProviderSupport support() const;
    // Re-checks every root; publishes files.roots_changed when one became available or unavailable, or its
    // free_bytes appeared, disappeared or moved by kFreeSpaceStep since the last event (PROTOCOL.md §10.1).
    bool probe();
    void start(std::int64_t poll_ms = 5000);  // probe() on a background thread (USB drives come and go)
    void stop();

    static constexpr std::uint64_t kFreeSpaceStep = 64ull << 20;
    nlohmann::json roots() const;  // {roots: [{id, available, writable:false, free_bytes?}]}
    // `path` is "" for the root. NotFound: unknown root, missing, hidden, through a link or outside the root.
    Outcome<nlohmann::json> list(const std::string& root, const std::string& path, std::size_t offset,
                                 std::size_t limit) const;
    Outcome<nlohmann::json> stat(const std::string& root, const std::string& path) const;

private:
    struct Root {
        FileRoot def;
        std::string real;  // realpath of def.path when available
        bool available = false;
        std::optional<std::uint64_t> free, reported;  // now, and at the last event (or the start)
    };
    bool check(Root& r) const;
    void measure(Root& r) const;
    bool hidden_path(const std::string& p) const;
    struct Found;
    Outcome<Found> resolve(const std::string& root, const std::string& path) const;

    IFilesProvider* provider_;
    EventBus& bus_;
    std::vector<std::string> hidden_;
    mutable std::mutex mu_;
    std::vector<Root> roots_;
    std::thread poller_;
    std::condition_variable cv_;
    bool stopping_ = false;
};

}  // namespace nova::hen
