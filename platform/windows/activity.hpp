// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace librestory {

// While one of these exists, Windows does not slow this process down because its window
// is hidden or behind another one, and the computer does not go to sleep on its own. The
// screen may still turn off. For work that someone waits for, such as an export.
class LongWork {
public:
    LongWork();
    ~LongWork();
    LongWork(const LongWork&) = delete;
    LongWork& operator=(const LongWork&) = delete;
    // How many exist.
    static int count();

private:
    void* request_; // null if Windows refused it
};

// Only the speed, for the rest of the life of this process.
void keepFullSpeed();

} // namespace librestory
