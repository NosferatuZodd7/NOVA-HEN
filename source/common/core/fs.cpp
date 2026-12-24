// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/fs.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace nova::hen {

namespace {

std::vector<std::string> split(const std::string& p) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i <= p.size()) {
        std::size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        if (j > i) out.push_back(p.substr(i, j - i));
        i = j + 1;
    }
    return out;
}

// Lexical normalization: drops "." and resolves ".." (never above the root).
std::vector<std::string> normalize(const std::string& p) {
    std::vector<std::string> out;
    for (auto& c : split(p)) {
        if (c == ".") continue;
        if (c == "..") {
            if (!out.empty() && out.back() != "..") out.pop_back();
            else if (p.empty() || p[0] != '/') out.push_back(c);
            continue;
        }
        out.push_back(c);
    }
    return out;
}

Status write_all(int fd, const std::string& data) {
    std::size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return Status::backend_error(std::string("write failed: ") + std::strerror(errno));
        off += static_cast<std::size_t>(n);
    }
    return ok_status();
}

}  // namespace

Outcome<std::string> read_file(const std::string& path) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return Outcome<std::string>::unavailable("cannot open " + path);
    std::string out;
    char buf[16384];
    for (;;) {
        ssize_t n = ::read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            ::close(fd);
            return Outcome<std::string>::backend_error("read failed: " + path);
        }
        if (n == 0) break;
        out.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fd);
    return Outcome<std::string>::ok(std::move(out));
}

Status write_file_atomic(const std::string& path, const std::string& data, bool private_mode) {
    const std::string parent = parent_dir(path);
    if (!parent.empty()) (void)make_dirs(parent);
    const std::string tmp = path + ".tmp";
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, private_mode ? 0600 : 0644);
    if (fd < 0) return Status::backend_error("cannot create " + tmp);
    Status s = write_all(fd, data);
    ::fsync(fd);
    ::close(fd);
    if (!s || std::rename(tmp.c_str(), path.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return s ? Status::backend_error("rename failed: " + path) : s;
    }
    return ok_status();
}

bool path_exists(const std::string& path) {
    struct stat st {};
    return ::lstat(path.c_str(), &st) == 0;
}

bool is_regular_file(const std::string& path) {
    struct stat st {};
    return ::lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

Outcome<std::uint64_t> file_size(const std::string& path) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) return Outcome<std::uint64_t>::unavailable("no such file " + path);
    return Outcome<std::uint64_t>::ok(static_cast<std::uint64_t>(st.st_size));
}

std::string parent_dir(const std::string& path) {
    auto pos = path.find_last_of('/');
    if (pos == std::string::npos) return {};
    return pos == 0 ? "/" : path.substr(0, pos);
}

Status make_dirs(const std::string& path) {
    std::string cur = !path.empty() && path[0] == '/' ? "/" : "";
    for (auto& c : split(path)) {
        cur += c;
        if (::mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST)
            return Status::backend_error("mkdir failed: " + cur + ": " + std::strerror(errno));
        cur += "/";
    }
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return Status::backend_error("not a directory: " + path);
    return ok_status();
}

Status remove_tree(const std::string& path) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) return errno == ENOENT ? ok_status() : Status::backend_error("lstat failed: " + path);
    if (S_ISDIR(st.st_mode)) {
        auto names = list_dir(path);
        if (!names) return Status::from(names);
        for (auto& n : names.value()) {
            Status s = remove_tree(path + "/" + n);
            if (!s) return s;
        }
        if (::rmdir(path.c_str()) != 0) return Status::backend_error("rmdir failed: " + path);
        return ok_status();
    }
    if (::unlink(path.c_str()) != 0) return Status::backend_error("unlink failed: " + path);
    return ok_status();
}

Status rename_path(const std::string& from, const std::string& to) {
    if (std::rename(from.c_str(), to.c_str()) != 0)
        return Status::backend_error("rename " + from + " -> " + to + ": " + std::strerror(errno));
    return ok_status();
}

Status copy_file(const std::string& from, const std::string& to) {
    auto data = read_file(from);
    if (!data) return Status::from(data);
    int fd = ::open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return Status::backend_error("cannot create " + to);
    Status s = write_all(fd, data.value());
    ::fsync(fd);
    ::close(fd);
    return s;
}

Outcome<std::vector<std::string>> list_dir(const std::string& path) {
    DIR* d = ::opendir(path.c_str());
    if (!d) return Outcome<std::vector<std::string>>::unavailable("cannot open directory " + path);
    std::vector<std::string> out;
    while (dirent* e = ::readdir(d)) {
        std::string n = e->d_name;
        if (n != "." && n != "..") out.push_back(n);
    }
    ::closedir(d);
    return Outcome<std::vector<std::string>>::ok(out);
}

bool is_safe_relative_path(const std::string& rel) {
    if (rel.empty() || rel.size() > 1024 || rel.front() == '/') return false;
    if (rel.find('\0') != std::string::npos || rel.find('\\') != std::string::npos) return false;
    for (const auto& part : split(rel))
        if (part == "..") return false;
    return true;
}

bool is_within(const std::string& root, const std::string& path) {
    if (root.empty() || path.empty() || (root[0] == '/') != (path[0] == '/')) return false;
    const auto r = normalize(root);
    const auto p = normalize(path);
    if (p.size() < r.size()) return false;
    for (std::size_t i = 0; i < r.size(); ++i)
        if (r[i] != p[i]) return false;
    return true;
}

bool is_connected_socket(int fd) {
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISSOCK(st.st_mode)) return false;
    sockaddr_storage peer{};
    socklen_t len = sizeof peer;
    return ::getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &len) == 0;
}

bool lock_file(const std::string& path, int& fd) {
    fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0 || ::flock(fd, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK) return true;
    ::close(fd);
    fd = -1;
    return false;
}

bool peer_closed_after_write(int fd) {
    char c;
    const ssize_t n = ::recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    if (n < 0) return errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;  // reset already
    if (n > 0) return false;
    // Asked again and again: FreeBSD's poll() with no events is not woken by a reset.
    for (int left = 10; is_connected_socket(fd); --left) {
        if (left == 0) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

}  // namespace nova::hen
