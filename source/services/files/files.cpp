// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/files.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>

#include <nova/protocol/envelope.hpp>
#include <nova/protocol/websocket.hpp>

#include "nova_hen/common/fs.hpp"
#include "nova_hen/core/clock.hpp"

using nlohmann::json;

namespace nova::hen {

namespace {

// Never reachable through any root: walking them can stall or crash a console (CAPABILITY_FEASIBILITY.md §4.7).
const char* const kKernelTrees[] = {"/dev", "/proc", "/sys", "/kern"};
// shortcut: a directory is read up to this many names and the page says "truncated"; page by name if it bites.
constexpr std::size_t kMaxNames = 65536;

std::string real_path(const std::string& p) {
    char buf[PATH_MAX];
    return ::realpath(p.c_str(), buf) ? std::string(buf) : std::string();
}

json entry(const std::string& name, const struct stat& st) {
    const char* type = S_ISDIR(st.st_mode)   ? "dir"
                       : S_ISREG(st.st_mode) ? "file"
                       : S_ISLNK(st.st_mode) ? "symlink"
                                             : "other";
    json e = {{"name", name}, {"type", type}, {"mtime", iso8601(static_cast<std::int64_t>(st.st_mtime) * 1000)}};
    if (S_ISREG(st.st_mode)) e["size"] = static_cast<std::uint64_t>(st.st_size);
    return e;
}

// PROTOCOL.md §10.1: names that are not valid UTF-8 or hold a character §4.2 removes are left out.
bool showable(const std::string& n) {
    return nova::protocol::ws::is_valid_utf8(n) && nova::protocol::display_safe(n) == n;
}

const char* kNotFound = "no such entry in this root";  // the same answer for missing, hidden, linked or outside

std::string not_available(const std::string& root) { return "root " + root + " is not available now"; }

}  // namespace

class FilesService::Disk {
public:
    Disk(std::shared_ptr<IFilesProvider> provider, std::string nova_dir);
    json look(const FileRoot& def) const;  // {available, free_bytes?}
    Outcome<json> list(const FileRoot& def, const std::string& path, std::size_t offset, std::size_t limit) const;
    Outcome<json> stat(const FileRoot& def, const std::string& path) const;

private:
    struct Found {
        std::string full;
        struct stat st {};
    };
    std::string real_root(const FileRoot& def) const;  // its realpath; empty: not available
    bool hidden_path(const std::string& p) const;
    Outcome<Found> resolve(const FileRoot& def, const std::string& path) const;

    std::shared_ptr<IFilesProvider> provider_;
    std::vector<std::string> hidden_;
};

FilesService::Disk::Disk(std::shared_ptr<IFilesProvider> provider, std::string nova_dir) : provider_(std::move(provider)) {
    std::vector<std::string> hide(std::begin(kKernelTrees), std::end(kKernelTrees));
    hide.push_back(std::move(nova_dir));
    if (provider_)
        for (auto& h : provider_->hidden()) hide.push_back(h);
    for (auto& h : hide) {
        if (h.empty() || h[0] != '/') continue;
        hidden_.push_back(h);
        // shortcut: read at start, on this thread, with no limit: these are on the console's own disk. Resolve them through
        // DriveReads if one may ever be on a USB drive.
        std::string r = real_path(h);  // also its resolved form, when it exists
        if (!r.empty() && r != h) hidden_.push_back(r);
    }
}

FilesService::FilesService(std::shared_ptr<IFilesProvider> provider, std::string nova_dir, EventBus& bus,
                           std::chrono::milliseconds max_wait)
    : provider_(std::move(provider)), bus_(bus), disk_(std::make_shared<const Disk>(provider_, std::move(nova_dir))), reads_(max_wait) {
    if (provider_ && provider_->support().supported)
        for (auto& def : provider_->roots()) roots_.push_back({def, false, {}, {}});
    look(false);  // first state: no event
    for (auto& r : roots_) r.reported = r.free;
}

FilesService::~FilesService() { stop(); }

ProviderSupport FilesService::support() const {
    if (!provider_) return {false, false, {"no files provider on this platform"}};
    return provider_->support();
}

bool FilesService::Disk::hidden_path(const std::string& p) const {
    for (const auto& h : hidden_)
        if (is_within(h, p)) return true;
    return false;
}

std::string FilesService::Disk::real_root(const FileRoot& def) const {
    struct stat st {};
    // The root itself must be an absolute path to a real directory, not a link to one.
    if (def.path.empty() || def.path[0] != '/' || ::lstat(def.path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return {};
    if (def.mount_point) {  // st_dev instead of getmntinfo: plain POSIX, and it sees a drive come and go
        struct stat parent {};
        if (::lstat(parent_dir(def.path).c_str(), &parent) != 0 || parent.st_dev == st.st_dev) return {};
    }
    std::string real = real_path(def.path);
    return real.empty() || hidden_path(real) || hidden_path(def.path) ? std::string() : real;
}

json FilesService::Disk::look(const FileRoot& def) const {
    const std::string real = real_root(def);
    json o = {{"available", !real.empty()}};
    if (!real.empty())
        if (const auto free = provider_->free_bytes(real)) o["free_bytes"] = *free;
    return o;
}

bool FilesService::look(bool announce) {
    std::unique_lock<std::mutex> lk(mu_);
    std::vector<std::pair<std::size_t, Reads::Request>> asked;
    for (std::size_t i = 0; i < roots_.size(); ++i)
        asked.emplace_back(i, reads_.begin(roots_[i].def.id, "look", [disk = disk_, def = roots_[i].def] {
                               return Outcome<json>::ok(disk->look(def));
                           }, /*first=*/true));  // behind the requests, a drive that is only busy would look stuck
    bool any = false;
    for (;;) {
        bool changed = false;
        for (auto it = asked.begin(); it != asked.end();) {
            const auto a = it->second.poll();
            if (!a) {
                ++it;
                continue;
            }
            Root& r = roots_[it->first];
            const json o = *a ? a->value() : json{{"available", false}};  // no answer: not available
            const bool was = r.available;
            r.available = o["available"];
            r.free = o.contains("free_bytes") ? std::optional<std::uint64_t>(o["free_bytes"]) : std::nullopt;
            const bool moved = r.free.has_value() != r.reported.has_value() ||
                               (r.free && (*r.free > *r.reported ? *r.free - *r.reported : *r.reported - *r.free) >= kFreeSpaceStep);
            changed = changed || was != r.available || moved;
            it = asked.erase(it);
        }
        if (changed && announce) {
            for (auto& r : roots_) r.reported = r.free;
            lk.unlock();
            bus_.publish(BusEvent{"files.roots_changed"});
            lk.lock();
        }
        any = any || changed;
        if (asked.empty() || cv_.wait_for(lk, std::chrono::milliseconds(10), [this] { return stopping_; })) return any;
    }
}

void FilesService::start(std::int64_t poll_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    if (roots_.empty() || poller_.joinable()) return;
    stopping_ = false;
    poller_ = std::thread([this, poll_ms] {
        std::unique_lock<std::mutex> l(mu_);
        auto next = std::chrono::steady_clock::now() + std::chrono::milliseconds(poll_ms);
        while (!cv_.wait_until(l, next, [this] { return stopping_; })) {
            // From start to start, so a stuck drive makes no check later; checks missed meanwhile are not made up.
            next = std::max(next + std::chrono::milliseconds(poll_ms), std::chrono::steady_clock::now());
            l.unlock();
            probe();
            l.lock();
        }
    });
}

void FilesService::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (poller_.joinable()) poller_.join();
}

json FilesService::roots() const {
    std::lock_guard<std::mutex> lk(mu_);
    json arr = json::array();
    for (const auto& r : roots_) {
        json o = {{"id", r.def.id}, {"available", r.available}, {"writable", false}};
        if (r.available && r.free) o["free_bytes"] = *r.free;
        arr.push_back(std::move(o));
    }
    return {{"roots", arr}};
}

FilesService::Later FilesService::read(const std::string& root, const std::string& what,
                                       std::function<Outcome<json>(const FileRoot&)> fn) {
    auto now = [](Outcome<json> o) { return [o] { return std::optional<Outcome<json>>(o); }; };
    FileRoot def;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = std::find_if(roots_.begin(), roots_.end(), [&](const Root& x) { return x.def.id == root; });
        if (it == roots_.end()) return now(Outcome<json>::not_found("unknown root"));
        if (!it->available) return now(Outcome<json>::unavailable(not_available(root)));
        def = it->def;
    }
    return [r = reads_.begin(root, what, [def, fn = std::move(fn)] { return fn(def); })] { return r.poll(); };
}

FilesService::Later FilesService::list(const std::string& root, const std::string& path, std::size_t offset, std::size_t limit) {
    return read(root, "list " + std::to_string(offset) + " " + std::to_string(limit) + " " + path,
                [disk = disk_, path, offset, limit](const FileRoot& def) { return disk->list(def, path, offset, limit); });
}

FilesService::Later FilesService::stat(const std::string& root, const std::string& path) {
    return read(root, "stat " + path, [disk = disk_, path](const FileRoot& def) { return disk->stat(def, path); });
}

Outcome<FilesService::Disk::Found> FilesService::Disk::resolve(const FileRoot& def, const std::string& path) const {
    using R = Outcome<Found>;
    const std::string real = real_root(def);
    Found f;
    f.full = real;
    if (real.empty() || ::lstat(f.full.c_str(), &f.st) != 0) return R::unavailable(not_available(def.id));
    // Component by component with lstat: a symbolic link is never followed; only the last one may be one (stat).
    for (std::size_t i = 0; i < path.size();) {
        std::size_t j = std::min(path.find('/', i), path.size());
        f.full += "/" + path.substr(i, j - i);
        if (::lstat(f.full.c_str(), &f.st) != 0 || hidden_path(f.full)) return R::not_found(kNotFound);
        const bool last = j == path.size();
        if (!last && !S_ISDIR(f.st.st_mode)) return R::not_found(kNotFound);
        i = j + 1;
    }
    // Nothing in between was a link (or became one): the resolved path is the path itself, inside the root.
    const std::string checked = S_ISLNK(f.st.st_mode) ? parent_dir(f.full) : f.full;
    if (real_path(checked) != checked || !is_within(real, f.full)) return R::not_found(kNotFound);
    return R::ok(f);
}

Outcome<json> FilesService::Disk::list(const FileRoot& def, const std::string& path, std::size_t offset, std::size_t limit) const {
    auto f = resolve(def, path);
    if (!f) return Outcome<json>::from(f);
    const Found& d = f.value();
    if (!S_ISDIR(d.st.st_mode)) return Outcome<json>::not_found(kNotFound);  // also a link: never listed through
    int flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK;
#ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
#endif
    // Opened without following a link, and it must be the directory just checked; opendir must then read
    // that same directory (compared by device and inode), so a swap after the checks is refused.
    const int fd = ::open(d.full.c_str(), flags);
    struct stat a {}, b {};
    const bool same = fd >= 0 && ::fstat(fd, &a) == 0 && a.st_dev == d.st.st_dev && a.st_ino == d.st.st_ino;
    DIR* dir = same ? ::opendir(d.full.c_str()) : nullptr;
    if (dir && (::fstat(dirfd(dir), &b) != 0 || b.st_dev != a.st_dev || b.st_ino != a.st_ino)) {
        ::closedir(dir);
        dir = nullptr;
    }
    if (fd >= 0) ::close(fd);
    if (!dir) return Outcome<json>::not_found(kNotFound);
    std::vector<std::string> names;
    bool truncated = false;
    int err = 0;
    for (;;) {
        errno = 0;  // the end and an error (a drive pulled out) both give a null pointer
        const dirent* e = ::readdir(dir);
        if (!e) {
            err = errno;
            break;
        }
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (names.size() >= kMaxNames) {
            truncated = true;
            break;
        }
        if (showable(n) && !hidden_path(d.full + "/" + n)) names.push_back(std::move(n));
    }
    ::closedir(dir);
    if (err != 0) return Outcome<json>::unavailable("the folder could not be read to its end (errno " + std::to_string(err) + ")");
    std::sort(names.begin(), names.end());
    json items = json::array();
    for (std::size_t i = offset; i < names.size() && i < offset + limit; ++i) {
        struct stat st {};
        if (::lstat((d.full + "/" + names[i]).c_str(), &st) == 0) items.push_back(entry(names[i], st));  // gone: skipped
    }
    json out = {{"items", items},
                {"next_cursor", offset + limit < names.size() ? json(std::to_string(offset + limit)) : json(nullptr)}};
    if (truncated) out["truncated"] = true;
    return Outcome<json>::ok(std::move(out));
}

Outcome<json> FilesService::Disk::stat(const FileRoot& def, const std::string& path) const {
    auto f = resolve(def, path);
    if (!f) return Outcome<json>::from(f);
    return Outcome<json>::ok(entry(path.empty() ? "" : path.substr(path.rfind('/') + 1), f.value().st));
}

}  // namespace nova::hen
