// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <vector>

#include "core/runtime/sound_output.hpp"

namespace librestory {

// The outputs that are connected now, without the default as an entry of its own.
std::vector<SoundDevice> windowsSounds();

// An empty id is the default of Windows. It never touches the system volume.
std::unique_ptr<SoundOutput> openWindowsSound(int rate, const std::string& id = {});

// Registers the calling thread for multimedia scheduling until destroyed. The
// one-hour trial of phase 1 needed it to stay on time.
class PlaybackPriority {
public:
    PlaybackPriority();
    ~PlaybackPriority();
    PlaybackPriority(const PlaybackPriority&) = delete;
    PlaybackPriority& operator=(const PlaybackPriority&) = delete;

private:
    void* task_ = nullptr;
};

// Waits for about a millisecond. A normal wait of that length takes about 16,
// and Windows 11 can ignore a request for finer timers.
class ShortWait {
public:
    ShortWait();
    ~ShortWait();
    ShortWait(const ShortWait&) = delete;
    ShortWait& operator=(const ShortWait&) = delete;
    void operator()();

private:
    void* timer_ = nullptr;
};

} // namespace librestory
