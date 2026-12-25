// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "engine/media/gpu.hpp"
#include "engine/media/media.hpp"

namespace librestory::media {

// How the colors of an HDR picture become those of a usual screen.
//
// Codes become light in units of the white of a page, 203 cd/m2 as in ITU-R BT.2408.
// BT.2020 colors become BT.709 ones, and those outside are cut off. Up to half of that
// white, nothing changes. Brighter parts are pressed together, so that 1000 cd/m2 is
// the white of the result. All three colors are scaled by the largest one, which keeps
// their hue.
// ponytail: the brightest light that a file declares is not used, so a film that was
// made for 4000 cd/m2 loses details in its brightest parts.
struct Tone {
    enum Kind { None, Pq, Hlg } kind = None;
    bool wide = false; // BT.2020 colors
    bool operator==(const Tone&) const = default;
};
Tone toneOf(const AVFrame&);

namespace tone {
inline constexpr double white = 203, brightest = 1000, knee = .5;
// bent(x) = scale * (x + a) / (x + b) above the knee: 1 at the brightest, and as steep
// as the straight part at the knee.
struct Bend {
    double a, b, scale;
};
Bend bend();
} // namespace tone

// Writes one 0xffRRGGBB value for each pixel of a picture with three planes of 16 bits,
// from which the rows make red, green and blue. The scaler of FFmpeg 9.1 does not do that:
// its RGB with 16 bits is up to 0.4 percent off, and in one format bright greens are lost.
void toned(const AVFrame& from, Tone, const Rows&, std::uint32_t* to);
inline constexpr Rows planarRgb{{{0, 0, 255, 0}, {255, 0, 0, 0}, {0, 255, 0, 0}}}; // AV_PIX_FMT_GBRP16

} // namespace librestory::media
