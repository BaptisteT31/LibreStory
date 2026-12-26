// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/cube.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

#include "tests/check.hpp"

using namespace librestory;

namespace {

std::string solid(int size, const auto& make, const std::string& head = "") {
    std::string text = "TITLE \"A look\"\n# a comment\n" + head + "LUT_3D_SIZE " + std::to_string(size) + "\n\n";
    for (int b = 0; b < size; ++b)
        for (int g = 0; g < size; ++g)
            for (int r = 0; r < size; ++r) {
                const auto place = [&](int i) { return static_cast<double>(i) / (size - 1); };
                char line[80];
                const std::array<double, 3> color = make(place(r), place(g), place(b));
                std::snprintf(line, sizeof line, "%.6f %.6f %.6f\n", color[0], color[1], color[2]);
                text += line;
            }
    return text;
}

Image noise(int width, int height) {
    std::mt19937 random(5);
    Image picture{width, height, Pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height)), true};
    for (auto& pixel : picture.pixels) pixel = static_cast<std::uint32_t>(random());
    return picture;
}

int farthest(const Image& a, const Image& b) {
    CHECK(a.pixels.size() == b.pixels.size());
    int most = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i)
        for (int c = 0; c < 4; ++c) most = std::max(most, std::abs(static_cast<int>(a.pixels[i] >> (8 * c) & 255) - static_cast<int>(b.pixels[i] >> (8 * c) & 255)));
    return most;
}

void reads() {
    const auto same = [](double r, double g, double b) { return std::array{r, g, b}; };
    const auto good = solid(3, same);
    CHECK(readCube(good) && readCube(good)->solid && readCube(good)->colors.size() == 27 && readCube(good)->colors[1] == (std::array{.5f, 0.f, 0.f}));
    std::string windows = "\xef\xbb\xbf";
    for (const char c : good) windows += c == '\n' ? "\r\n" : std::string(1, c);
    CHECK(readCube(windows) && readCube(windows)->colors == readCube(good)->colors);
    CHECK(readCube("LUT_1D_SIZE 2\n0 0 0\n1 1e0 +1.0") && !readCube("LUT_1D_SIZE 2\n0 0 0\n1 1e0 +1.0")->solid);
    for (const std::string& bad : {std::string(), std::string("text"), good + "0 0 0\n", good.substr(0, good.size() - 10), std::string("0 0 0\n1 1 1\n"),
                                  std::string("LUT_3D_SIZE 1\n0 0 0\n"), std::string("LUT_3D_SIZE 100000\n"), std::string("LUT_3D_SIZE -2\n"), std::string("LUT_1D_SIZE 2\nLUT_3D_SIZE 2\n"),
                                  std::string("LUT_1D_SIZE 2\n0 0 0\n1 1\n"), std::string("LUT_1D_SIZE 2\n0 0 0\n1 1 nan\n"), std::string("LUT_1D_SIZE 2\n0 0 0\n1 1 1 1\n"),
                                  std::string("LUT_1D_SIZE 2\nDOMAIN_MAX 0 1 1\n0 0 0\n1 1 1\n")})
        CHECK(readCube(bad).error() == Error::UnsupportedMedia);
    std::mt19937 random(7);
    for (int i = 0; i < 20'000; ++i) { // whatever is in the file
        std::string damaged = good;
        for (int k = 0; k < 3; ++k) damaged[random() % damaged.size()] = static_cast<char>(random());
        if (const auto cube = readCube(damaged)) CHECK(cube->colors.size() == 27 || !cube->solid);
    }
}

void changesColors() {
    const Image picture = noise(97, 61);
    const auto same = [](double r, double g, double b) { return std::array{r, g, b}; };
    for (const int size : {2, 17, 33}) CHECK(looking(picture, *readCube(solid(size, same)), 1).pixels == picture.pixels);
    // A table that is linear is exact between its entries. Channels keep their order.
    const auto turned = [](double r, double g, double b) { return std::array{1 - g, b, r / 2 + g / 4}; };
    const Cube cube = *readCube(solid(5, turned));
    const Image all = looking(picture, cube, 1), half = looking(picture, cube, .5), none = looking(picture, cube, 0);
    CHECK(none.pixels == picture.pixels && all.transparent);
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const auto part = [&](const Image& from, int shift) { return static_cast<double>(from.pixels[i] >> shift & 255); };
        const double r = part(picture, 16), g = part(picture, 8), b = part(picture, 0);
        const std::array want{255 - g, b, r / 2 + g / 4}, was{r, g, b};
        CHECK(part(all, 24) == part(picture, 24));
        for (std::size_t c = 0; c < 3; ++c) {
            const int shift = 16 - 8 * static_cast<int>(c);
            CHECK(std::abs(part(all, shift) - want[c]) <= .51 && std::abs(part(half, shift) - (want[c] + was[c]) / 2) <= .51);
        }
    }
    // With tetrahedra, the largest and the smallest channel are exact too. With a cube
    // around the color instead, or with its axes in a wrong order, they are not.
    const Image ends = looking(picture, *readCube(solid(2, [](double r, double g, double b) { return std::array{std::max({r, g, b}), std::min({r, g, b}), g}; })), 1);
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const std::uint32_t was = picture.pixels[i], r = was >> 16 & 255, g = was >> 8 & 255, b = was & 255;
        CHECK(ends.pixels[i] == ((was & 0xff000000) | std::max({r, g, b}) << 16 | std::min({r, g, b}) << 8 | g));
    }
    // The ends of the table: a value of .25 is its first entry, and one of .75 its last.
    const Image dark = looking(picture, *readCube(solid(2, same, "DOMAIN_MIN .25 .25 .25\nDOMAIN_MAX .75 .75 .75\n")), 1);
    const Image line = looking(picture, *readCube("LUT_1D_SIZE 3\nLUT_1D_INPUT_RANGE .25 .75\n0 0 0\n.5 .5 .5\n1 1 1\n"), 1);
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
        const double was = static_cast<double>(picture.pixels[i] & 255) / 255;
        CHECK(std::abs(static_cast<double>(dark.pixels[i] & 255) - std::clamp((was - .25) * 2, 0., 1.) * 255) <= .51);
    }
    CHECK(farthest(dark, line) <= 1);

    const Image large = noise(1920, 1080);
    const Cube usual = *readCube(solid(33, turned));
    std::vector<double> times;
    for (int i = 0; i < 21; ++i) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(looking(large, usual, 1).pixels.size() == large.pixels.size());
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::ranges::sort(times);
    std::printf("Looks: 1920 x 1080 in %.1f ms, the median of 21\n", times[10]);
}

// Makes files for cube.py, or compares with those that FFmpeg made from them.
void forFFmpeg(const std::string& folder, bool compare) {
    const Image picture = noise(320, 180);
    const std::string look = solid(17, [](double r, double g, double b) {
        return std::array{std::pow(r, .7) * (1 - .3 * b), .5 + .5 * std::sin(5 * g + 3 * r) * b, std::clamp(b * b + r * g * .4, 0., 1.)};
    });
    if (!compare) {
        std::ofstream(folder + "/look.cube", std::ios::binary) << look;
        std::ofstream(folder + "/in.bgra", std::ios::binary).write(reinterpret_cast<const char*>(picture.pixels.data()), static_cast<std::streamsize>(picture.pixels.size() * 4));
        return;
    }
    std::ifstream file(folder + "/out.bgra", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
    Image other = picture;
    CHECK(bytes.size() == picture.pixels.size() * 4);
    std::copy(bytes.begin(), bytes.end(), reinterpret_cast<char*>(other.pixels.data()));
    const int off = farthest(looking(picture, *readCube(look), 1), other);
    std::printf("Off by at most %d from FFmpeg\n", off);
    CHECK(off <= 1); // the last step of rounding
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3) return forFFmpeg(argv[2], std::string(argv[1]) == "compare"), 0;
    reads();
    changesColors();
}
