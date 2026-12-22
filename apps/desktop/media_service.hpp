// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "engine/audio/mixer.hpp"
#include "platform/windows/service.hpp"
#include "workers/media/client.hpp"

namespace librestory {

// Starts the media process of the editor. The program is next to the editor.
// Tests replace it before the first use.
inline Services& mediaServices() {
    static Services start = [] { return startService(programFolder() / "librestory-media.exe"); };
    return start;
}

// Reads sound through a media process, which must outlive the mixer.
inline Mixer::Open soundFrom(MediaProcess& media) {
    return [&media](const std::filesystem::path& file, int stream, std::stop_token stop) -> Result<std::unique_ptr<SoundSource>> {
        auto reader = RemoteAudio::open(media, file, stream, stop, {.open = std::chrono::minutes{30}});
        if (!reader) return reader.error();
        return std::unique_ptr<SoundSource>(std::make_unique<SoundOf<RemoteAudio>>(std::move(reader).value()));
    };
}

} // namespace librestory
