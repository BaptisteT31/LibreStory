// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace librestory {

// A sound device that plays queued stereo samples and counts them. The count is
// the clock of playback. Used by one thread at a time.
class SoundOutput {
public:
    static constexpr int blockSize = 1024; // samples per write, the last one can be shorter

    virtual ~SoundOutput() = default; // stops at once
    // Copies the samples. False if the queue is full.
    virtual bool write(const std::int16_t* stereo, int count) = 0;
    // The queue fills before the clock starts.
    virtual void start() = 0;
    // Samples played since start(). It stops counting while the queue is empty.
    virtual std::int64_t played() = 0;
};

struct SoundDevice {
    std::string id;   // the same after a restart
    std::string name; // UTF-8, for people
};

// Opens the device with this id, or the default one if the id is empty. Null if
// there is no usable device.
using SoundOutputs = std::function<std::unique_ptr<SoundOutput>(int rate, const std::string& id)>;

} // namespace librestory
