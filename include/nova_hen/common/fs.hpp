// SPDX-License-Identifier: GPL-3.0-or-later
// Small POSIX file helpers. Plain POSIX on purpose: the PS4 payload libc lacks
// symbols that libc++'s std::filesystem needs (openat, unlinkat, fchmodat, ...).
// Writes are atomic (temp file + rename) so a crash never leaves a half-written
// NOVA file behind.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

Outcome<std::string> read_file(const std::string& path);
Status write_file_atomic(const std::string& path, const std::string& data, bool private_mode = false);

bool path_exists(const std::string& path);      // does not follow a final symlink
bool is_regular_file(const std::string& path);  // false for symlinks
Outcome<std::uint64_t> file_size(const std::string& path);
Status make_dirs(const std::string& path);      // mkdir -p
Status remove_tree(const std::string& path);    // rm -rf, never follows symlinks; Ok if absent
Status rename_path(const std::string& from, const std::string& to);
Status copy_file(const std::string& from, const std::string& to);
Outcome<std::vector<std::string>> list_dir(const std::string& path);  // names without . and ..
std::string parent_dir(const std::string& path);

// True if `rel` is a safe relative path: non-empty, not absolute, no "..", no NUL/backslash.
bool is_safe_relative_path(const std::string& rel);

// True if `fd` is a socket with a connected peer. The console payloads show the pairing code only on
// such a stdout (the loader's connection), never on klog, a console device, a pipe or a file (PROTOCOL.md 4.2).
bool is_connected_socket(int fd);
// Right after a write to such a socket: true if nobody can have read it, because the peer had closed the connection.
// A peer that only finished sending looks the same until its system answers the write, so this waits up to 200 ms then.
bool peer_closed_after_write(int fd);
// Takes a lock on `path` (created if missing) for as long as the process lives or until `fd` is closed. False only when
// someone else holds it; a file system without locks gives true and may leave `fd` at -1.
bool lock_file(const std::string& path, int& fd);
// True if `path` (after lexical normalization) is `root` or inside it.
bool is_within(const std::string& root, const std::string& path);

}  // namespace nova::hen
