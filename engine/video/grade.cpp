// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/grade.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace librestory {

Image graded(const Image& picture, const Grade& grade) {
    const auto real = [](const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); };
    const double power = std::exp2(-real(grade.brightness)), slope = 1 + real(grade.contrast), warmth = real(grade.warmth) / 4;
    constexpr int one = 1 << 14; // white, much finer than the steps of a picture
    const auto table = [&](double factor) {
        std::array<int, 256> values{};
        for (std::size_t i = 0; i < values.size(); ++i) {
            const double value = std::pow(std::min(1., static_cast<double>(i) / 255 * factor), power);
            values[i] = static_cast<int>(std::lround(std::clamp(.5 + (value - .5) * slope, 0., 1.) * one));
        }
        return values;
    };
    const auto red = table(1 + warmth), green = table(1), blue = table(1 - warmth);
    const int saturation = static_cast<int>(std::lround((1 + real(grade.saturation)) * one));

    Image out{picture.width, picture.height, Pixels(picture.pixels.size()), picture.transparent, picture.fullWidth, picture.fullHeight};
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const std::uint32_t pixel = picture.pixels[i];
        const int r = red[pixel >> 16 & 255], g = green[pixel >> 8 & 255], b = blue[pixel & 255];
        const int gray = (871 * r + 2929 * g + 296 * b + 2048) >> 12; // the weights add up to 4096
        const auto code = [&](int value) {
            const int moved = std::clamp(gray + (((value - gray) * saturation + one / 2) >> 14), 0, one);
            return static_cast<std::uint32_t>((moved * 255 + one / 2) >> 14);
        };
        out.pixels[i] = (pixel & 0xff000000) | code(r) << 16 | code(g) << 8 | code(b);
    }
    return out;
}

} // namespace librestory
