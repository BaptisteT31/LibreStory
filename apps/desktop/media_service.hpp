// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "platform/windows/service.hpp"
#include "workers/media/client.hpp"

namespace librestory {

// Starts the media process of the editor. The program is next to the editor.
// Tests replace it before the first use.
inline Services& mediaServices() {
    static Services start = [] { return startService(programFolder() / "librestory-media.exe"); };
    return start;
}

} // namespace librestory
