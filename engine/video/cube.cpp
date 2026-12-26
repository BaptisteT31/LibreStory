// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/cube.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>

#include "engine/video/rows.hpp"

namespace librestory {
namespace {

constexpr int largestSolid = 129, largestLine = 65536;

std::string_view word(std::string_view& line) {
    constexpr std::string_view spaces = " \t\r";
    line.remove_prefix(std::min(line.find_first_not_of(spaces), line.size()));
    const auto end = std::min(line.find_first_of(spaces), line.size());
    const auto found = line.substr(0, end);
    line.remove_prefix(end);
    return found;
}

template <class T>
std::optional<T> number(std::string_view text) {
    if (text.starts_with('+')) text.remove_prefix(1);
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    if constexpr (std::is_floating_point_v<T>)
        if (!std::isfinite(value) || std::abs(value) > 1e6f) return std::nullopt;
    return value;
}

std::optional<std::array<float, 3>> color(std::string_view line) {
    std::array<float, 3> values{};
    for (float& value : values) {
        const auto found = number<float>(word(line));
        if (!found) return std::nullopt;
        value = *found;
    }
    if (!word(line).empty()) return std::nullopt;
    return values;
}

} // namespace

Result<Cube> readCube(std::string_view file) {
    if (file.starts_with("\xef\xbb\xbf")) file.remove_prefix(3);
    Cube cube;
    std::size_t wanted = 0;
    while (!file.empty()) {
        const auto end = std::min(file.find_first_of("\r\n"), file.size());
        std::string_view line = file.substr(0, end);
        file.remove_prefix(std::min(end + 1, file.size()));
        std::string_view rest = line;
        const auto first = word(rest);
        if (first.empty() || first.starts_with('#')) continue;
        if ((first[0] >= 'A' && first[0] <= 'Z') || (first[0] >= 'a' && first[0] <= 'z')) {
            if (first == "LUT_1D_SIZE" || first == "LUT_3D_SIZE") {
                const auto size = number<int>(word(rest));
                // Some files have one of each, which only a few programs understand.
                if (cube.size || !size || *size < 2 || *size > (first == "LUT_3D_SIZE" ? largestSolid : largestLine)) return Error::UnsupportedMedia;
                cube.size = *size;
                cube.solid = first == "LUT_3D_SIZE";
                const auto side = static_cast<std::size_t>(*size);
                wanted = cube.solid ? side * side * side : side;
                cube.colors.reserve(wanted);
            } else if (first == "DOMAIN_MIN" || first == "DOMAIN_MAX") {
                const auto ends = color(rest);
                if (!ends) return Error::UnsupportedMedia;
                (first == "DOMAIN_MIN" ? cube.low : cube.high) = *ends;
            } else if (first == "LUT_1D_INPUT_RANGE" || first == "LUT_3D_INPUT_RANGE") {
                const auto low = number<float>(word(rest)), high = number<float>(word(rest));
                if (!low || !high) return Error::UnsupportedMedia;
                cube.low.fill(*low);
                cube.high.fill(*high);
            }
            continue; // a title, or something that changes no color
        }
        const auto next = color(line);
        if (!next || cube.colors.size() == wanted) return Error::UnsupportedMedia;
        cube.colors.push_back(*next);
    }
    if (!wanted || cube.colors.size() != wanted) return Error::UnsupportedMedia;
    for (std::size_t c = 0; c < 3; ++c)
        if (!(cube.high[c] > cube.low[c])) return Error::UnsupportedMedia;
    return cube;
}

Image looking(const Image& picture, const Cube& cube, double strength) {
    // Where each value of a channel falls: the entry below it, and how far it is to the next one.
    struct Place {
        std::size_t entry;
        float part;
    };
    std::array<std::array<Place, 256>, 3> places;
    const auto share = static_cast<float>(std::clamp(strength, 0., 1.));
    for (std::size_t c = 0; c < 3; ++c)
        for (std::size_t i = 0; i < 256; ++i) {
            const float at = std::clamp((static_cast<float>(i) / 255 - cube.low[c]) / (cube.high[c] - cube.low[c]), 0.f, 1.f) * static_cast<float>(cube.size - 1);
            const auto entry = std::min(static_cast<std::size_t>(at), static_cast<std::size_t>(cube.size - 2));
            places[c][i] = {entry, at - static_cast<float>(entry)};
        }
    const auto code = [&](float value, std::uint32_t was) {
        const float old = static_cast<float>(was);
        return static_cast<std::uint32_t>(std::clamp(old + (value * 255 - old) * share, 0.f, 255.f) + .5f);
    };
    std::array<std::array<std::uint32_t, 256>, 3> lines{};
    if (!cube.solid)
        for (std::size_t c = 0; c < 3; ++c)
            for (std::size_t i = 0; i < 256; ++i) {
                const auto [entry, part] = places[c][i];
                lines[c][i] = code(cube.colors[entry][c] * (1 - part) + cube.colors[entry + 1][c] * part, static_cast<std::uint32_t>(i));
            }

    Image out{picture.width, picture.height, Pixels(picture.pixels.size()), picture.transparent, picture.fullWidth, picture.fullHeight};
    const std::size_t side = static_cast<std::size_t>(cube.size);
    forRows(picture.height, workersFor(picture.pixels.size()), [&](int y, int) {
        const auto width = static_cast<std::size_t>(picture.width), begin = static_cast<std::size_t>(y) * width;
        for (std::size_t i = begin; i < begin + width; ++i) {
            const std::uint32_t pixel = picture.pixels[i], r = pixel >> 16 & 255, g = pixel >> 8 & 255, b = pixel & 255;
            if (!cube.solid) {
                out.pixels[i] = (pixel & 0xff000000) | lines[0][r] << 16 | lines[1][g] << 8 | lines[2][b];
                continue;
            }
            // From the corner below to the one above, along the axes with the longest way first.
            struct Way {
                float part;
                std::size_t step;
            };
            Way x{places[0][r].part, 1}, z{places[1][g].part, side}, w{places[2][b].part, side * side};
            std::size_t at = places[0][r].entry + side * (places[1][g].entry + side * places[2][b].entry);
            if (x.part < z.part) std::swap(x, z);
            if (z.part < w.part) std::swap(z, w);
            if (x.part < z.part) std::swap(x, z);
            const auto &p0 = cube.colors[at], &p1 = cube.colors[at += x.step], &p2 = cube.colors[at += z.step], &p3 = cube.colors[at += w.step];
            const float a = 1 - x.part, d = x.part - z.part, e = z.part - w.part, f = w.part;
            const auto mixed = [&](std::size_t c) { return a * p0[c] + d * p1[c] + e * p2[c] + f * p3[c]; };
            out.pixels[i] = (pixel & 0xff000000) | code(mixed(0), r) << 16 | code(mixed(1), g) << 8 | code(mixed(2), b);
        }
    });
    return out;
}

} // namespace librestory
