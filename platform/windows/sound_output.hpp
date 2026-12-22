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

} // namespace librestory
