// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "engine/media/media.hpp"

namespace librestory::media {

// A PNG or JPEG file, read by the decoders of Windows. Upright, as a camera marked it.
// ponytail: color profiles are ignored, so a wide-gamut photo looks a little paler.
class Still {
public:
    // Nothing if the file is something else. Throws Failed if it is one but cannot be read.
    static std::optional<Still> open(const MediaFile&, const ReadLimits&);
    const std::string& format() const { return format_; }
    int width() const { return width_; }
    int height() const { return height_; }
    // Fitted into a box without enlarging it. The colors are not multiplied by the
    // opacity. The pixels are valid until the next call.
    ImageConverter::View show(int maximumWidth, int maximumHeight);

private:
    std::vector<std::uint8_t> bytes_; // of the file, because a decoded photo takes much more
    std::string format_;
    int width_ = 0, height_ = 0, turn_ = 0;
    std::vector<std::uint32_t> pixels_;
    int shownWidth_ = 0, shownHeight_ = 0;
    bool transparent_ = false;
};

} // namespace librestory::media
