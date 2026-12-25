// SPDX-License-Identifier: GPL-3.0-only
#include "engine/media/tone.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "engine/video/rows.hpp"

namespace librestory::media {
namespace {

constexpr std::size_t steps = 4096; // of a code, four for each of ten bits

// ST 2084, in units of white.
double pq(double code) {
    constexpr double m1 = 2610. / 16384, m2 = 2523. / 4096 * 128, c1 = 3424. / 4096, c2 = 2413. / 4096 * 32, c3 = 2392. / 4096 * 32;
    const double power = std::pow(code, 1 / m2);
    return 10000 / tone::white * std::pow(std::max(power - c1, 0.) / (c2 - c3 * power), 1 / m1);
}

// ARIB STD-B67: light of the scene, from 0 to 1.
double hlg(double code) {
    constexpr double a = 0.17883277, b = 1 - 4 * a;
    const double c = .5 - a * std::log(4 * a);
    return code <= .5 ? code * code / 3 : (std::exp((code - c) / a) + b) / 12;
}

template <class Curve>
std::vector<float> table(std::size_t size, const Curve& curve) {
    std::vector<float> values(size);
    for (std::size_t i = 0; i < size; ++i) values[i] = static_cast<float>(curve(static_cast<double>(i) / static_cast<double>(size - 1)));
    return values;
}

const std::vector<std::uint8_t>& codes() {
    static const auto made = [] {
        std::vector<std::uint8_t> values(65536);
        for (std::size_t i = 0; i < values.size(); ++i) {
            const double light = static_cast<double>(i) / 65535;
            values[i] = static_cast<std::uint8_t>(255 * (light <= 0.0031308 ? light * 12.92 : 1.055 * std::pow(light, 1 / 2.4) - 0.055) + 0.5);
        }
        return values;
    }();
    return made;
}

} // namespace

Tone toneOf(const AVFrame& frame) {
    Tone tone;
    if (frame.color_trc == AVCOL_TRC_SMPTE2084) tone.kind = Tone::Pq;
    else if (frame.color_trc == AVCOL_TRC_ARIB_STD_B67) tone.kind = Tone::Hlg;
    else return tone;
    tone.wide = frame.color_primaries == AVCOL_PRI_BT2020 || frame.color_primaries == AVCOL_PRI_UNSPECIFIED;
    return tone;
}

tone::Bend tone::bend() {
    constexpr double peak = brightest / white, j = knee;
    const double a = -j * j * (peak - 1) / (j * j - 2 * j + peak), b = (j * j - 2 * j * peak + peak) / (peak - 1);
    return {a, b, (b * b + 2 * b * j + j * j) / (b - a)};
}

void toned(const AVFrame& from, Tone tone, const Rows& rows, std::uint32_t* to) {
    static const auto pqLight = table(steps, pq), hlgLight = table(steps, hlg);
    // What a screen of 1000 cd/m2 adds to the light of the scene.
    static const auto screen = table(65536, [](double light) { return tone::brightest / tone::white * std::pow(light, .2); });
    const auto& code = codes();
    const auto& light = tone.kind == Tone::Pq ? pqLight : hlgLight;
    const tone::Bend bend = tone::bend();
    const auto a = static_cast<float>(bend.a), b = static_cast<float>(bend.b), scale = static_cast<float>(bend.scale);
    constexpr auto knee = static_cast<float>(tone::knee);
    const auto width = static_cast<std::size_t>(from.width);
    forRows(from.height, workersFor(width * static_cast<std::size_t>(from.height)), [&](int y, int) {
        const auto plane = [&](int i) { return reinterpret_cast<const std::uint16_t*>(from.data[i] + static_cast<std::ptrdiff_t>(y) * from.linesize[i]); };
        const auto *first = plane(0), *second = plane(1), *third = plane(2);
        std::uint32_t* const row = to + static_cast<std::size_t>(y) * width;
        // Each row, for a table index instead of 255ths.
        std::array<std::array<float, 4>, 3> to4096 = rows;
        for (auto& line : to4096) {
            for (std::size_t i = 0; i < 3; ++i) line[i] *= (steps - 1) / 255.f / 65535.f;
            line[3] = line[3] * ((steps - 1) / 255.f) + .5f;
        }
        const auto lit = [&](const std::array<float, 4>& line, float a0, float a1, float a2) {
            return light[static_cast<std::size_t>(std::clamp(line[0] * a0 + line[1] * a1 + line[2] * a2 + line[3], 0.f, static_cast<float>(steps - 1)))];
        };
        const auto done = [&](float value) { return std::uint32_t{code[static_cast<std::size_t>(std::clamp(value, 0.f, 1.f) * 65535 + .5f)]}; };
        for (std::size_t x = 0; x < width; ++x) {
            const float a0 = first[x], a1 = second[x], a2 = third[x];
            float red = lit(to4096[0], a0, a1, a2), green = lit(to4096[1], a0, a1, a2), blue = lit(to4096[2], a0, a1, a2);
            if (tone.kind == Tone::Hlg) {
                const float gain = screen[static_cast<std::size_t>(std::min(.2627f * red + .678f * green + .0593f * blue, 1.f) * 65535 + .5f)];
                red *= gain, green *= gain, blue *= gain;
            }
            if (tone.wide) {
                const float r = 1.660491f * red - .587641f * green - .07285f * blue, g = -.12455f * red + 1.1329f * green - .008349f * blue;
                blue = -.018151f * red - .100579f * green + 1.11873f * blue;
                red = r, green = g;
            }
            const float most = std::max({red, green, blue});
            const float part = most <= knee ? 1 : scale * (most + a) / ((most + b) * most);
            row[x] = 0xff000000 | done(red * part) << 16 | done(green * part) << 8 | done(blue * part);
        }
    });
}

} // namespace librestory::media
