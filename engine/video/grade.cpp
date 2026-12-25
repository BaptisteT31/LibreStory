// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/grade.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "engine/video/rows.hpp"

namespace librestory {

Image graded(const Image& picture, const Grade& grade) {
    const auto real = [](const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); };
    const double power = std::exp2(-real(grade.brightness)), slope = 1 + real(grade.contrast), warmth = real(grade.warmth) / 4;
    const double dark = real(grade.shadows) * (grade.shadows > Rational{0} ? 2 : 1), light = real(grade.highlights) * (grade.highlights < Rational{0} ? 2 : 1);
    constexpr int one = 1 << 14; // white, much finer than the steps of a picture
    const auto table = [&](double factor) {
        std::array<int, 256> values{};
        for (std::size_t i = 0; i < values.size(); ++i) {
            double value = std::pow(std::min(1., static_cast<double>(i) / 255 * factor), power);
            value += value * (1 - value) * (dark * (1 - value) * (1 - value) + light * value * value);
            values[i] = static_cast<int>(std::lround(std::clamp(.5 + (value - .5) * slope, 0., 1.) * one));
        }
        return values;
    };
    const auto red = table(1 + warmth), green = table(1), blue = table(1 - warmth);
    const int saturation = static_cast<int>(std::lround((1 + real(grade.saturation)) * one));

    // Opacity in 255ths by how much green or blue is above the other two.
    const auto screen = [&](const Rational& removed) {
        std::array<int, 256> opacity{};
        const double none = .42 - .4 * real(removed);
        for (std::size_t i = 0; i < opacity.size(); ++i)
            opacity[i] = removed == Rational{0} ? 255 : static_cast<int>(std::lround(std::clamp((none - static_cast<double>(i) / 255) / (none * .75), 0., 1.) * 255));
        return opacity;
    };
    const bool noGreen = grade.noGreen != Rational{0}, noBlue = grade.noBlue != Rational{0}, keyed = noGreen || noBlue;
    const auto greens = screen(grade.noGreen), blues = screen(grade.noBlue);

    Image out{picture.width, picture.height, Pixels(picture.pixels.size()), picture.transparent || keyed, picture.fullWidth, picture.fullHeight};
    forRows(picture.height, workersFor(picture.pixels.size()), [&](int y, int) {
        const auto width = static_cast<std::size_t>(picture.width), first = static_cast<std::size_t>(y) * width;
        for (std::size_t i = first; i < first + width; ++i) {
            std::uint32_t pixel = picture.pixels[i];
            if (keyed) {
                const int red8 = pixel >> 16 & 255, green8 = pixel >> 8 & 255, blue8 = pixel & 255;
                const int aboveGreen = noGreen ? std::max(0, green8 - std::max(red8, blue8)) : 0, aboveBlue = noBlue ? std::max(0, blue8 - std::max(red8, green8)) : 0;
                // Only one of them can be above the others.
                const int left = greens[static_cast<std::size_t>(aboveGreen)] * blues[static_cast<std::size_t>(aboveBlue)] / 255;
                const auto opacity = (pixel >> 24) * static_cast<std::uint32_t>(left) / 255;
                pixel = opacity << 24 | (pixel & 0xff0000) | static_cast<std::uint32_t>(green8 - aboveGreen) << 8 | static_cast<std::uint32_t>(blue8 - aboveBlue);
            }
            const int r = red[pixel >> 16 & 255], g = green[pixel >> 8 & 255], b = blue[pixel & 255];
            const int gray = (871 * r + 2929 * g + 296 * b + 2048) >> 12; // the weights add up to 4096
            const auto code = [&](int value) {
                const int moved = std::clamp(gray + (((value - gray) * saturation + one / 2) >> 14), 0, one);
                return static_cast<std::uint32_t>((moved * 255 + one / 2) >> 14);
            };
            out.pixels[i] = (pixel & 0xff000000) | code(r) << 16 | code(g) << 8 | code(b);
        }
    });
    return out;
}

} // namespace librestory
