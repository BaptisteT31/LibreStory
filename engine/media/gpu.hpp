// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <memory>

#include "engine/media/ffmpeg.hpp"

namespace librestory::media {

struct Size {
    int width;
    int height;
};

// Largest size with the display aspect that fits, for a picture before rotation.
Size fit(Size picture, const StreamInfo&, Size box);
// The declared matrix, or the usual one for the size of the picture.
int matrixOf(const AVFrame&);
// Where a color sample lies in its group of pixels, in 1/256 of the distance between
// two pixels. Undeclared is the usual place: on the left column, between the rows.
struct ColorPlace {
    int x = 0, y = 128;
    bool operator==(const ColorPlace&) const = default;
};
ColorPlace colorPlaceOf(const AVFrame&);
// Rows for red, green and blue from 0 to 255, by which Y, U, V and 1 are multiplied. The
// values are parts of 255, or with more bits parts of 65535, where ten bits are the
// upper ones.
using Rows = std::array<std::array<float, 4>, 3>;
Rows rowsFor(const AVFrame&, bool deep);

// Converts pictures that the GPU decoded, on the same GPU, so that only pixels of
// the wanted size travel to the memory of the CPU. ImageConverter is the reference:
// both use the same filter and formulas, and differ by the rounding of its weights.
class GpuConverter {
public:
    GpuConverter();
    ~GpuConverter();
    // Null if this GPU or format is not supported. Throws if the GPU fails.
    // The pixels are valid until the next call.
    const std::uint32_t* convert(const AVFrame&, const StreamInfo&, Size wanted);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace librestory::media
