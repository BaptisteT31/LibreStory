// SPDX-License-Identifier: GPL-3.0-only
#include "platform/windows/activity.hpp"

#include <windows.h>

#include <optional>

#include "tests/check.hpp"

using namespace librestory;

namespace {

// Whether this process asked not to be slowed down.
bool full() {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    CHECK(GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state));
    return (state.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) && !(state.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED);
}

} // namespace

int main() {
    CHECK(!full() && LongWork::count() == 0);
    std::optional<LongWork> first, second;
    first.emplace();
    CHECK(full() && LongWork::count() == 1);
    second.emplace();
    first.reset(); // the other one still needs it
    CHECK(full() && LongWork::count() == 1);
    second.reset();
    CHECK(!full() && LongWork::count() == 0);
    keepFullSpeed();
    first.emplace();
    first.reset();
    CHECK(full());
}
