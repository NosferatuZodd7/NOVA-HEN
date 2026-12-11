// SPDX-License-Identifier: GPL-3.0-or-later
#include "nova_hen/common/fs.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace nova::hen {

Outcome<std::string> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return Outcome<std::string>::unavailable("cannot open " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) return Outcome<std::string>::backend_error("read failed: " + path);
    return Outcome<std::string>::ok(ss.str());
}

Status write_file_atomic(const std::string& path, const std::string& data, bool private_mode) {
    std::error_code ec;
    fs::path p(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    const std::string tmp = path + ".tmp";
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, private_mode ? 0600 : 0644);
    if (fd < 0) return Status::backend_error("cannot create " + tmp);
    std::size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n <= 0) {
            ::close(fd);
            ::unlink(tmp.c_str());
            return Status::backend_error("write failed: " + tmp);
        }
        off += static_cast<std::size_t>(n);
    }
    ::fsync(fd);
    ::close(fd);
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return Status::backend_error("rename failed: " + path);
    }
    return ok_status();
}

bool is_safe_relative_path(const std::string& rel) {
    if (rel.empty() || rel.size() > 1024 || rel.front() == '/') return false;
    if (rel.find('\0') != std::string::npos || rel.find('\\') != std::string::npos) return false;
    for (const auto& part : fs::path(rel)) {
        if (part == "..") return false;
    }
    return true;
}

bool is_within(const std::string& root, const std::string& path) {
    const fs::path r = fs::path(root).lexically_normal();
    const fs::path p = fs::path(path).lexically_normal();
    auto rit = r.begin();
    auto pit = p.begin();
    for (; rit != r.end(); ++rit, ++pit) {
        if (rit->empty()) continue;  // trailing separator
        if (pit == p.end() || *rit != *pit) return false;
    }
    return true;
}

}  // namespace nova::hen
