// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <span>

#include "engine/media/media.hpp"

namespace librestory {

struct WriterSettings {
    int width = 0; // even
    int height = 0;
    Rational frameRate{0};
    int sampleRate = 0;
    // FFV1 and 24-bit FLAC in Matroska, else H.264 and AAC in MP4.
    bool lossless = false;
    // Tries the encoder of a GPU first.
    bool hardware = true;
};

// Writes one picture stream and one stereo sound stream to a file. Give both in
// turn, about one frame at a time, because the file interleaves them. A file
// that was not finished is not playable, and the caller removes it.
class MediaWriter {
public:
    // Replaces the file.
    static Result<MediaWriter> create(const std::filesystem::path&, const WriterSettings&);
    MediaWriter(MediaWriter&&) noexcept;
    MediaWriter& operator=(MediaWriter&&) noexcept;
    ~MediaWriter();

    bool hardware() const;
    // Each call returns nothing if it succeeded. After an error, stop.
    std::optional<Error> picture(const Image&); // the next frame
    std::optional<Error> sound(std::span<const float> stereo); // the next samples, clipped to full scale
    std::optional<Error> finish();

private:
    struct State;
    explicit MediaWriter(std::unique_ptr<State>);
    std::unique_ptr<State> state_;
};

} // namespace librestory
