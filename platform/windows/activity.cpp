// SPDX-License-Identifier: GPL-3.0-only
#include "platform/windows/activity.hpp"

#include <windows.h>

#include <mutex>

namespace librestory {
namespace {

std::mutex mutex;
int works = 0;
bool always = false;

// Off means that Windows decides again.
void fullSpeed(bool on) {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = on ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
}

} // namespace

LongWork::LongWork() {
    wchar_t reason[] = L"LibreStory is writing a file or listening to speech";
    REASON_CONTEXT context{};
    context.Version = POWER_REQUEST_CONTEXT_VERSION;
    context.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
    context.Reason.SimpleReasonString = reason;
    request_ = PowerCreateRequest(&context);
    if (request_ == INVALID_HANDLE_VALUE) request_ = nullptr;
    if (request_) PowerSetRequest(request_, PowerRequestSystemRequired);
    const std::lock_guard lock(mutex);
    if (++works == 1) fullSpeed(true);
}

LongWork::~LongWork() {
    if (request_) CloseHandle(request_); // ends the request too
    const std::lock_guard lock(mutex);
    if (--works == 0 && !always) fullSpeed(false);
}

int LongWork::count() {
    const std::lock_guard lock(mutex);
    return works;
}

void keepFullSpeed() {
    const std::lock_guard lock(mutex);
    always = true;
    fullSpeed(true);
}

} // namespace librestory
