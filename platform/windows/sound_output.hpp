// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/runtime/sound_output.hpp"

namespace librestory {

// The default Windows output. It never touches the system volume.
std::unique_ptr<SoundOutput> openWindowsSound(int rate);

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
