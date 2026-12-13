// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/services/files.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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

}  // namespace

struct FilesService::Found {
    std::string full;
    struct stat st {};
};

FilesService::FilesService(IFilesProvider* provider, std::string nova_dir, EventBus& bus) : provider_(provider), bus_(bus) {
    std::vector<std::string> hide(std::begin(kKernelTrees), std::end(kKernelTrees));
    hide.push_back(std::move(nova_dir));
    if (provider_)
        for (auto& h : provider_->hidden()) hide.push_back(h);
    for (auto& h : hide) {
        if (h.empty() || h[0] != '/') continue;
        hidden_.push_back(h);
        std::string r = real_path(h);  // also its resolved form, when it exists
        if (!r.empty() && r != h) hidden_.push_back(r);
    }
    if (provider_ && provider_->support().supported)
        for (auto& def : provider_->roots()) {
            Root r{def, {}, false, {}, {}};
            r.available = check(r);  // first state: no event
            measure(r);
            r.reported = r.free;
            roots_.push_back(r);
        }
}

FilesService::~FilesService() { stop(); }

ProviderSupport FilesService::support() const {
    if (!provider_) return {false, false, {"no files provider on this platform"}};
    return provider_->support();
}

bool FilesService::hidden_path(const std::string& p) const {
    for (const auto& h : hidden_)
        if (is_within(h, p)) return true;
    return false;
}

bool FilesService::check(Root& r) const {
    struct stat st {};
    // The root itself must be an absolute path to a real directory, not a link to one.
    if (r.def.path.empty() || r.def.path[0] != '/' || ::lstat(r.def.path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    if (r.def.mount_point) {  // st_dev instead of getmntinfo: plain POSIX, and it sees a drive come and go
        struct stat parent {};
        if (::lstat(parent_dir(r.def.path).c_str(), &parent) != 0 || parent.st_dev == st.st_dev) return false;
    }
    r.real = real_path(r.def.path);
    return !r.real.empty() && !hidden_path(r.real) && !hidden_path(r.def.path);
}

void FilesService::measure(Root& r) const {
    r.free = r.available && provider_ ? provider_->free_bytes(r.real) : std::nullopt;
}

bool FilesService::probe() {
    std::vector<Root> copy;
    {
        std::lock_guard<std::mutex> lk(mu_);
        copy = roots_;
    }
    bool changed = false;
    for (auto& r : copy) {
        const bool was = r.available;
        r.available = check(r);
        measure(r);
        const bool moved = r.free.has_value() != r.reported.has_value() ||
                           (r.free && (*r.free > *r.reported ? *r.free - *r.reported : *r.reported - *r.free) >= kFreeSpaceStep);
        changed = changed || was != r.available || moved;
    }
    if (changed)
        for (auto& r : copy) r.reported = r.free;
    {
        std::lock_guard<std::mutex> lk(mu_);
        roots_ = std::move(copy);
    }
    if (changed) bus_.publish(BusEvent{"files.roots_changed"});
    return changed;
}

void FilesService::start(std::int64_t poll_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    if (roots_.empty() || poller_.joinable()) return;
    stopping_ = false;
    poller_ = std::thread([this, poll_ms] {
        std::unique_lock<std::mutex> l(mu_);
        while (!cv_.wait_for(l, std::chrono::milliseconds(poll_ms), [this] { return stopping_; })) {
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

Outcome<FilesService::Found> FilesService::resolve(const std::string& root_id, const std::string& path) const {
    using R = Outcome<Found>;
    Root r;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = std::find_if(roots_.begin(), roots_.end(), [&](const Root& x) { return x.def.id == root_id; });
        if (it == roots_.end()) return R::not_found("unknown root");
        r = *it;
    }
    if (!r.available || !check(r)) return R::unavailable("root " + root_id + " is not available now");
    Found f;
    f.full = r.real;
    if (::lstat(f.full.c_str(), &f.st) != 0) return R::unavailable("root " + root_id + " is not available now");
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
    if (real_path(checked) != checked || !is_within(r.real, f.full)) return R::not_found(kNotFound);
    return R::ok(f);
}

Outcome<json> FilesService::list(const std::string& root, const std::string& path, std::size_t offset, std::size_t limit) const {
    auto f = resolve(root, path);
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
    while (dirent* e = ::readdir(dir)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (names.size() >= kMaxNames) {
            truncated = true;
            break;
        }
        if (showable(n) && !hidden_path(d.full + "/" + n)) names.push_back(std::move(n));
    }
    ::closedir(dir);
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

Outcome<json> FilesService::stat(const std::string& root, const std::string& path) const {
    auto f = resolve(root, path);
    if (!f) return Outcome<json>::from(f);
    return Outcome<json>::ok(entry(path.empty() ? "" : path.substr(path.rfind('/') + 1), f.value().st));
}

}  // namespace nova::hen
