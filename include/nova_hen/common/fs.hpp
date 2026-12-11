// SPDX-License-Identifier: GPL-3.0-or-later
// Small file helpers. Writes are atomic (temp file + rename) so a crash never
// leaves a half-written NOVA file behind.
#pragma once

#include <string>

#include "nova_hen/core/outcome.hpp"

namespace nova::hen {

Outcome<std::string> read_file(const std::string& path);
Status write_file_atomic(const std::string& path, const std::string& data, bool private_mode = false);
// True if `rel` is a safe relative path: non-empty, not absolute, no "..", no NUL/backslash.
bool is_safe_relative_path(const std::string& rel);
// True if `path` (after lexical normalization) is `root` or inside it.
bool is_within(const std::string& root, const std::string& path);

}  // namespace nova::hen
