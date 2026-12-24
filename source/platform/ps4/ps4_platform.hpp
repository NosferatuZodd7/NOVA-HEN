// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen::ps4 {

// PS4 backend built with ps4-payload-sdk. Uses only functions declared in that
// SDK's public headers (FreeBSD libc / POSIX); everything else reports
// Unsupported. What was seen on a console: docs/COMPATIBILITY_MATRIX.md.
Platform make_platform(const std::string& data_dir);

}  // namespace nova::hen::ps4
