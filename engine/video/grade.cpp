// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/grade.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "engine/video/rows.hpp"

namespace librestory {
namespace {

double real(const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); }

} // namespace

std::vector<double> curved(const std::vector<CurvePoint>& points, std::vector<double> values) {
    const std::size_t count = points.size();
    if (count < 2) return values;
    std::vector<double> x, y, wide, steep, slope(count);
    for (const CurvePoint& point : points) {
        x.push_back(real(point.from));
        y.push_back(real(point.to));
    }
    for (std::size_t i = 0; i + 1 < count; ++i) {
        wide.push_back(x[i + 1] - x[i]);
        steep.push_back((y[i + 1] - y[i]) / wide[i]);
    }
    for (std::size_t i = 1; i + 1 < count; ++i) { // level at a hill or a valley
        const double a = 2 * wide[i] + wide[i - 1], b = wide[i] + 2 * wide[i - 1];
        slope[i] = steep[i - 1] * steep[i] <= 0 ? 0 : (a + b) / (a / steep[i - 1] + b / steep[i]);
    }
    const auto end = [](double wide0, double wide1, double steep0, double steep1) {
        const double found = ((2 * wide0 + wide1) * steep0 - wide0 * steep1) / (wide0 + wide1);
        if (found * steep0 <= 0) return 0.;
        return steep0 * steep1 <= 0 && std::abs(found) > 3 * std::abs(steep0) ? 3 * steep0 : found;
    };
    if (count == 2) slope[0] = slope[1] = steep[0];
    else {
        slope[0] = end(wide[0], wide[1], steep[0], steep[1]);
        slope[count - 1] = end(wide[count - 2], wide[count - 3], steep[count - 2], steep[count - 3]);
    }
    for (double& value : values) {
        const double at = std::clamp(value, x.front(), x.back());
        const auto i = std::min(count - 2, static_cast<std::size_t>(std::upper_bound(x.begin(), x.end(), at) - x.begin()) - 1);
        const double h = wide[i], t = (at - x[i]) / h, u = 1 - t;
        value = std::clamp(u * u * ((1 + 2 * t) * y[i] + t * h * slope[i]) + t * t * ((3 - 2 * t) * y[i + 1] - u * h * slope[i + 1]), 0., 1.);
    }
    return values;
}

Image graded(const Image& picture, const Grade& grade) {
    const double power = std::exp2(-real(grade.brightness)), slope = 1 + real(grade.contrast), warmth = real(grade.warmth) / 4;
    const double dark = real(grade.shadows) * (grade.shadows > Rational{0} ? 2 : 1), light = real(grade.highlights) * (grade.highlights < Rational{0} ? 2 : 1);
    constexpr int one = 1 << 14; // white, much finer than the steps of a picture
    const auto table = [&](double factor, const std::vector<CurvePoint>& own) {
        std::vector<double> values(256);
        for (std::size_t i = 0; i < values.size(); ++i) {
            double value = std::pow(std::min(1., static_cast<double>(i) / 255 * factor), power);
            value += value * (1 - value) * (dark * (1 - value) * (1 - value) + light * value * value);
            values[i] = std::clamp(.5 + (value - .5) * slope, 0., 1.);
        }
        values = curved(grade.curves[0], curved(own, std::move(values)));
        std::array<int, 256> steps{};
        std::ranges::transform(values, steps.begin(), [](double value) { return static_cast<int>(std::lround(value * one)); });
        return steps;
    };
    const auto red = table(1 + warmth, grade.curves[1]), green = table(1, grade.curves[2]), blue = table(1 - warmth, grade.curves[3]);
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
