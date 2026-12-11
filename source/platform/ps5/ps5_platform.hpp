// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

#include "nova_hen/platform/interfaces.hpp"

namespace nova::hen::ps5 {

// PS5 backend built with ps5-payload-sdk. Uses only functions declared in that
// SDK's public headers (FreeBSD libc / POSIX); everything else reports
// Unsupported. Build verified only: never run on a console.
Platform make_platform(const std::string& data_dir);

}  // namespace nova::hen::ps5
