// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/compose.hpp"
#include "engine/video/grade.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

#include "engine/video/rows.hpp"
#include "tests/check.hpp"

using namespace librestory;

namespace {

constexpr std::uint32_t black = 0xff000000, white = 0xffffffff;

Image plain(int width, int height, std::uint32_t color) {
    return {width, height, Pixels(static_cast<std::size_t>(width * height), color)};
}

std::uint32_t at(const Image& image, int x, int y) { return image.pixels[static_cast<std::size_t>(y * image.width + x)]; }

Image noise(int width, int height, std::mt19937& random) {
    Image image = plain(width, height, black);
    for (auto& pixel : image.pixels) pixel |= static_cast<std::uint32_t>(random()) & 0xffffff;
    return image;
}

Image one(const Image& picture, const Placement& placement, int width, int height) {
    const Drawing drawing{&picture, placement};
    return compose({&drawing, 1}, width, height);
}

double real(const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); }
double toLight(double code) { return code <= 0.04045 ? code / 12.92 : std::pow((code + 0.055) / 1.055, 2.4); }
double toCode(double light) { return light <= 0.0031308 ? light * 12.92 : 1.055 * std::pow(light, 1 / 2.4) - 0.055; }

// Round corners and a border.
void edges(std::mt19937& random) {
    const Image square = plain(20, 20, white), picture = noise(200, 200, random);
    Placement half;
    half.scale = Rational(1, 2);
    const auto drawn = [&](const Image& image, const Placement& place, const Edge& edge, Blend blend = Blend::Normal, std::uint32_t ground = black) {
        const Image below = plain(200, 200, ground);
        return compose(std::array{Drawing{&below, {}}, Drawing{.picture = &image, .placement = place, .blend = blend, .edge = edge}}, 200, 200);
    };
    const auto light = [](const Image& image) {
        double sum = 0;
        for (const std::uint32_t pixel : image.pixels) sum += toLight((pixel & 255) / 255.);
        return sum;
    };
    const double pi = std::acos(-1);
    // A square of 100 by 100 as a circle, with corners of 25, and turned.
    const Image circle = drawn(square, half, {Rational{1}});
    CHECK(std::abs(light(circle) - pi * 2500) < 10 && std::abs(light(drawn(square, half, {Rational(1, 2)})) - (10000 - (4 - pi) * 625)) < 10);
    CHECK(at(circle, 51, 100) == white && at(circle, 48, 100) == black && at(circle, 63, 63) == black && at(circle, 66, 66) == white);
    half.turn = Rational{33};
    CHECK(std::abs(light(drawn(square, half, {Rational{1}})) - pi * 2500) < 10 && std::abs(light(drawn(square, half, {Rational(1, 2)})) - (10000 - (4 - pi) * 625)) < 10);
    half.turn = Rational{0};
    // The border lies inside: 20 of 200 pixels are 5 percent twice.
    const Edge red{Rational{0}, Rational(1, 20), 0xff0000};
    const Image framed = drawn(square, half, red);
    for (const auto& [x, color] : {std::pair{49, black}, std::pair{50, 0xffff0000}, std::pair{59, 0xffff0000}, std::pair{60, white}, std::pair{139, white}, std::pair{140, 0xffff0000}, std::pair{149, 0xffff0000}, std::pair{150, black}})
        CHECK(at(framed, x, 100) == color && at(framed, 100, x) == color);
    const Image ring = drawn(square, half, {Rational{1}, Rational(1, 20), 0x000000});
    CHECK(std::abs(light(ring) - pi * 1600) < 10);
    Image clear = plain(20, 20, 0x00ffffff);
    clear.transparent = true;
    CHECK(std::abs(light(drawn(clear, half, {Rational{1}, Rational(1, 20), 0xffffff})) - pi * 900) < 30); // only the ring
    // After a crop, the corners are those of what is left: 50 by 100 with 25 at both ends.
    half.left = Rational(1, 2);
    CHECK(std::abs(light(drawn(square, half, {Rational{1}})) - (2500 + pi * 625)) < 10);
    std::swap(half.left, half.top);
    CHECK(std::abs(light(drawn(square, half, {Rational{1}})) - (2500 + pi * 625)) < 10);
    // Inside, the picture is what it is without an edge, also in a mirror and below a blend.
    const Image rounded = drawn(picture, {}, {Rational(1, 10)});
    for (int i = 0; i < 200; ++i) CHECK(at(rounded, i, 100) == at(picture, i, 100) && at(rounded, 100, i) == at(picture, 100, i));
    CHECK(at(rounded, 0, 0) == black);
    CHECK(at(drawn(square, {}, red, Blend::Multiply, 0xff808080), 3, 100) == 0xff800000 && at(drawn(square, {}, red, Blend::Multiply, 0xff808080), 100, 100) == 0xff808080);
    CHECK(!covers({.picture = &picture, .placement = {}, .edge = {Rational(1, 10)}}, 200, 200) && covers({.picture = &picture, .placement = {}, .edge = {Rational{0}, Rational{0}, 0}}, 200, 200));
}

// The same definition in floating point, one pixel at a time and without the
// shortcuts. Valid for pictures that are clearly enlarged, away from their edges.
int compareWithDefinition() {
    std::mt19937 random(7);
    const auto part = [&](int low, int high, int over) {
        return Rational(low + static_cast<int>(random() % static_cast<unsigned>(high - low + 1)), over);
    };
    int compared = 0;
    for (int round = 0; round < 100; ++round) {
        const Blend blend = round < 60 ? Blend::Normal : static_cast<Blend>(round % 4 + 1);
        const int width = 64 + static_cast<int>(random() % 60), height = 48 + static_cast<int>(random() % 40);
        const Image lower = noise(width, height, random);
        const Image upper = noise(9 + static_cast<int>(random() % 12), 7 + static_cast<int>(random() % 9), random);
        const Placement place{part(-40, 40, 100), part(-40, 40, 100), part(40, 250, 100), part(0, 40, 100),
                              part(0, 40, 100), part(0, 40, 100), part(0, 40, 100), part(0, 100, 100)};
        const std::array drawings{Drawing{&lower, {}}, Drawing{&upper, place, Rational{1}, {}, blend}};
        const Image got = compose(drawings, width, height);
        const double scale = real(place.scale) * std::min(double(width) / upper.width, double(height) / upper.height);
        const double wide = upper.width * scale, tall = upper.height * scale;
        const double left = width * (0.5 + real(place.x)) - wide / 2, top = height * (0.5 + real(place.y)) - tall / 2;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const double u = (x + 0.5 - left) / wide, v = (y + 0.5 - top) / tall;
                const double edge = std::min({std::abs(u - real(place.left)), std::abs(1 - real(place.right) - u),
                                              std::abs(v - real(place.top)), std::abs(1 - real(place.bottom) - v)});
                if (edge < 1e-9) continue; // a tie may go either way
                const bool inside = u > real(place.left) && u < 1 - real(place.right) && v > real(place.top) && v < 1 - real(place.bottom);
                const double sx = std::clamp(u * upper.width - 0.5, 0.0, upper.width - 1.0);
                const double sy = std::clamp(v * upper.height - 0.5, 0.0, upper.height - 1.0);
                for (int shift = 0; shift < 24; shift += 8) {
                    const auto value = [&](const Image& image, int px, int py) { return static_cast<double>(at(image, px, py) >> shift & 255) / 255; };
                    double want = value(lower, x, y);
                    if (inside) {
                        const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
                        const int x1 = std::min(x0 + 1, upper.width - 1), y1 = std::min(y0 + 1, upper.height - 1);
                        const double fx = sx - x0, fy = sy - y0;
                        double above = (value(upper, x0, y0) * (1 - fx) + value(upper, x1, y0) * fx) * (1 - fy) +
                                             (value(upper, x0, y1) * (1 - fx) + value(upper, x1, y1) * fx) * fy;
                        const double most = 1 - 2 * (1 - want) * (1 - above);
                        if (blend == Blend::Screen) above = 1 - (1 - want) * (1 - above);
                        if (blend == Blend::Add) above = std::min(1., want + above);
                        if (blend == Blend::Multiply) above *= want;
                        if (blend == Blend::Overlay) above = want < .5 ? 2 * want * above : most;
                        const double opacity = real(place.opacity);
                        want = toCode(toLight(want) * (1 - opacity) + toLight(above) * opacity);
                    }
                    const double error = std::abs(static_cast<double>(at(got, x, y) >> shift & 255) - want * 255);
                    // Dark codes are steep in light, so a rounding below the picture shows more there.
                    if (error > (inside ? 2.6 : 0.01)) {
                        std::fprintf(stderr, "round %d pixel %d,%d: %.2f codes away\n", round, x, y, error);
                        std::exit(1);
                    }
                    ++compared;
                }
            }
    }
    return compared;
}

// A turned picture. A quarter moves whole pixels, and other angles follow the definition.
void turned(std::mt19937& random) {
    const Image tall = noise(36, 64, random), wide = noise(64, 36, random);
    Placement quarter;
    quarter.turn = Rational{90};
    quarter.scale = Rational(64, 36); // 1:1
    const Image right = one(tall, quarter, 64, 36);
    quarter.turn = Rational{-90};
    const Image left = one(tall, quarter, 64, 36);
    quarter.turn = Rational{450};
    CHECK(one(tall, quarter, 64, 36).pixels == right.pixels);
    Placement half, whole;
    half.turn = Rational{180};
    whole.turn = Rational{-720};
    const Image over = one(wide, half, 64, 36);
    CHECK(one(wide, whole, 64, 36).pixels == wide.pixels);
    Drawing swapped{&wide, {}};
    swapped.mirrored = true;
    const Image mirror = compose({&swapped, 1}, 64, 36);
    swapped.placement.turn = Rational{180};
    const Image both = compose({&swapped, 1}, 64, 36);
    for (int y = 0; y < 36; ++y)
        for (int x = 0; x < 64; ++x) {
            CHECK(at(right, x, y) == at(tall, y, 63 - x) && at(left, x, y) == at(tall, 35 - y, x) && at(over, x, y) == at(wide, 63 - x, 35 - y));
            CHECK(at(mirror, x, y) == at(wide, 63 - x, y) && at(both, x, y) == at(wide, x, 35 - y));
        }
    CHECK(!covers({&wide, half}, 64, 36) && covers({&wide, whole}, 64, 36));
    // The crop stays where it is on the canvas, and the picture below it changes.
    swapped.placement = {};
    swapped.placement.left = Rational(1, 4);
    const Image cut = compose({&swapped, 1}, 64, 36);
    CHECK(at(cut, 15, 5) == black && at(cut, 16, 5) == at(wide, 47, 5) && at(cut, 63, 5) == at(wide, 0, 5));
    for (const int degrees : {17, 45, 133, -71, 200}) {
        Placement place{Rational(1, 10), Rational(-1, 20), Rational(6, 5), Rational(1, 10), Rational(1, 5), Rational(3, 10), Rational(1, 20)};
        place.turn = Rational{degrees};
        const int width = 320, height = 180;
        const Image ground = plain(width, height, 0xff204060), picture8 = noise(12, 9, random);
        for (const bool mirrored : {false, true}) {
            Drawing drawing{&picture8, place};
            drawing.mirrored = mirrored;
            const Image got = compose(std::array{Drawing{&ground, {}}, drawing}, width, height);
            const double angle = degrees * std::acos(-1) / 180, zoom = 1.2 * 20;
            int inside = 0;
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    const double dx = x + .5 - .6 * width, dy = y + .5 - .45 * height;
                    const double u = (dx * std::cos(angle) + dy * std::sin(angle)) / zoom, v = (dy * std::cos(angle) - dx * std::sin(angle)) / zoom;
                    const double edge = std::min({u + 6 - 1.2, 6 - 3.6 - u, v + 4.5 - 1.8, 4.5 - .45 - v}) * zoom;
                    if (edge < -1) CHECK(at(got, x, y) == 0xff204060);
                    if (edge < 1) continue;
                    ++inside;
                    const double a = std::clamp((mirrored ? -u : u) + 5.5, 0., 11.), b = std::clamp(v + 4., 0., 8.);
                    const int c = std::min(10, static_cast<int>(a)), r = std::min(7, static_cast<int>(b));
                    for (int shift = 0; shift < 24; shift += 8) {
                        const auto code = [&](int i, int j) { return static_cast<double>(at(picture8, i, j) >> shift & 255); };
                        const double want = (code(c, r) * (1 - a + c) + code(c + 1, r) * (a - c)) * (1 - b + r) + (code(c, r + 1) * (1 - a + c) + code(c + 1, r + 1) * (a - c)) * (b - r);
                        CHECK(std::abs(static_cast<double>(at(got, x, y) >> shift & 255) - want) < 3);
                    }
                }
            CHECK(inside > 15000);
        }
    }
    // An edge is smooth: some pixels of a white square on black are gray.
    const Image square = plain(20, 20, white);
    Placement tilted;
    tilted.scale = Rational(1, 2);
    tilted.turn = Rational{30};
    const Image shown = one(square, tilted, 200, 200);
    double light = 0;
    int gray = 0;
    for (const std::uint32_t pixel : shown.pixels) {
        light += toLight((pixel & 255) / 255.);
        gray += pixel != white && pixel != black;
    }
    CHECK(std::abs(light - 10000) < 30 && gray > 300); // 100 by 100, as when it is upright
    // Nothing is drawn with no opacity, and a blend works as before.
    tilted.opacity = Rational{0};
    CHECK(one(square, tilted, 200, 200).pixels == plain(200, 200, black).pixels);
    tilted.opacity = Rational{1};
    const Image ground = plain(200, 200, 0xff102030);
    CHECK(at(compose(std::array{Drawing{&ground, {}}, Drawing{&square, tilted, Rational{1}, {}, Blend::Multiply}}, 200, 200), 100, 100) == 0xff102030);
}

} // namespace

// The values of SciPy 1.17.1, scipy.interpolate.PchipInterpolator, at 0, 1/16, ... 1.
void curves() {
    struct Case {
        std::vector<std::pair<int, int>> points; // in percent
        std::array<double, 17> want;
    };
    const auto of = [](const std::vector<std::pair<int, int>>& percent) {
        std::vector<CurvePoint> points;
        for (const auto& [from, to] : percent) points.push_back({Rational(from, 100), Rational(to, 100)});
        return points;
    };
    std::vector<double> places;
    for (int i = 0; i <= 16; ++i) places.push_back(i / 16.);
    for (const Case& one : {
             Case{{{0, 10}, {25, 15}, {50, 75}, {100, 95}},
                  {0.1, 0.103485577, 0.113461538, 0.129206731, 0.15, 0.248002321, 0.438262599, 0.634391578, 0.75, 0.794234914, 0.83362069, 0.867834052, 0.896551724, 0.919450431, 0.936206897, 0.946497845, 0.95}},
             Case{{{0, 0}, {30, 60}, {40, 20}, {80, 20}, {100, 100}},
                  {0., 0.302300347, 0.480902778, 0.568359375, 0.597222222, 0.5828125, 0.2625, 0.2, 0.2, 0.2, 0.2, 0.2, 0.2, 0.205078125, 0.359375, 0.656901042, 1}},
             Case{{{10, 90}, {20, 85}, {90, 5}},
                  {0.9, 0.9, 0.889256569, 0.857639063, 0.816675063, 0.770315366, 0.718580794, 0.661311989, 0.598349594, 0.529534252, 0.454706604, 0.373707293, 0.28637696, 0.192556249, 0.0920858014, 0.05, 0.05}},
             Case{{{0, 0}, {10, 90}, {90, 91}, {100, 20}},
                  {0., 0.702619573, 0.900818661, 0.902669657, 0.90425702, 0.905600596, 0.906720229, 0.907635766, 0.90836705, 0.908933928, 0.909356244, 0.909653843, 0.909846572, 0.909954275, 0.909996797, 0.754699707, 0.2}}}) {
        const auto got = curved(of(one.points), places);
        for (std::size_t i = 0; i < got.size(); ++i) CHECK(std::abs(got[i] - one.want[i]) < 1e-8);
    }
    CHECK(std::abs(curved(of({{0, 0}, {100, 100}}), {.3})[0] - .3) < 1e-12);
    CHECK(curved({}, places) == places && curved(of({{40, 70}, {60, 30}}), {0, 1}) == (std::vector{.7, .3}));

    // On a picture: the one of the color first, then the one for all, before the saturation.
    std::mt19937 random(8);
    const Image picture = noise(64, 64, random);
    Grade grade;
    grade.curves[0] = of({{0, 0}, {50, 80}, {100, 100}});
    grade.curves[1] = of({{0, 100}, {100, 0}});
    grade.curves[3] = of({{20, 0}, {80, 60}});
    const Image got = graded(picture, grade);
    for (std::size_t i = 0; i < picture.pixels.size(); ++i)
        for (const std::size_t c : {0u, 1u, 2u}) { // blue, green, red
            const double from = (picture.pixels[i] >> (8 * c) & 255) / 255.;
            const double want = curved(grade.curves[0], curved(grade.curves[3 - c], {from}))[0] * 255;
            CHECK(std::abs(want - (got.pixels[i] >> (8 * c) & 255)) < .6);
        }
    grade.saturation = Rational{-1};
    for (const std::uint32_t pixel : graded(picture, grade).pixels) CHECK((pixel & 255) == (pixel >> 8 & 255) && (pixel & 255) == (pixel >> 16 & 255));
}

// The definition of the colors in floating point.
void colors() {
    std::mt19937 random(3);
    const Image picture = noise(97, 61, random);
    CHECK(graded(picture, {}).pixels == picture.pixels);
    double worst = 0;
    for (int round = 0; round < 200; ++round) {
        const auto part = [&] { return Rational(static_cast<int>(random() % 201) - 100, 100); };
        Grade grade{part(), part(), part(), part(), {}, {}, part(), part()};
        if (round < 12) { // one of them, at its end
            grade = {};
            grade.*std::array{&Grade::brightness, &Grade::contrast, &Grade::saturation, &Grade::warmth, &Grade::shadows, &Grade::highlights}[static_cast<std::size_t>(round / 2)] = Rational{round % 2 ? 1 : -1};
        }
        const Image got = graded(picture, grade);
        CHECK(got.width == 97 && got.height == 61);
        for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
            std::array<double, 3> want{}; // blue, green, red
            for (std::size_t c = 0; c < 3; ++c) {
                const double warm = c == 2 ? 1 + real(grade.warmth) / 4 : c == 0 ? 1 - real(grade.warmth) / 4 : 1;
                double value = std::pow(std::min(1., (picture.pixels[i] >> (8 * c) & 255) / 255. * warm), std::pow(2, -real(grade.brightness)));
                const double dark = real(grade.shadows), light = real(grade.highlights);
                value += (dark > 0 ? 2 * dark : dark) * value * std::pow(1 - value, 3) + (light < 0 ? 2 * light : light) * std::pow(value, 3) * (1 - value);
                want[c] = std::clamp((value - .5) * (1 + real(grade.contrast)) + .5, 0., 1.);
            }
            const double gray = .2126 * want[2] + .7152 * want[1] + .0722 * want[0];
            for (std::size_t c = 0; c < 3; ++c) {
                const double value = std::clamp(gray + (want[c] - gray) * (1 + real(grade.saturation)), 0., 1.) * 255;
                worst = std::max(worst, std::abs(value - (got.pixels[i] >> (8 * c) & 255)));
            }
        }
    }
    std::printf("Colors: off by at most %.2f of 255\n", worst);
    CHECK(worst < .6); // half a step is the rounding itself
    // The dark and light parts move, black and white stay, and the order of the grays too.
    Image grays = plain(256, 1, black);
    for (std::uint32_t i = 0; i < 256; ++i) grays.pixels[i] |= i * 0x010101;
    for (const int dark : {-1, 0, 1})
        for (const int light : {-1, 0, 1}) {
            Grade grade;
            grade.shadows = Rational{dark};
            grade.highlights = Rational{light};
            const Image got = graded(grays, grade);
            CHECK(got.pixels.front() == black && got.pixels.back() == white && std::ranges::is_sorted(got.pixels));
            const auto moved = [&](int from) { return static_cast<int>(at(got, from, 0) & 255) - from; };
            if (!light) CHECK(dark == 0 ? moved(64) == 0 : dark * moved(64) > 20 && std::abs(moved(230)) < 2);
            if (!dark) CHECK(light == 0 ? moved(191) == 0 : light * moved(191) > 20 && std::abs(moved(25)) < 2);
        }
    // Gray stays gray without warmth, and a transparent picture keeps its opacity.
    Image veil = plain(2, 1, 0x40808080);
    veil.transparent = true;
    const Image light = graded(veil, {Rational(1, 2), Rational(1, 4), Rational{1}, {}});
    CHECK(light.transparent && at(light, 0, 0) >> 24 == 0x40 && (at(light, 0, 0) & 255) > 0x80 && (at(light, 0, 0) & 255) == (at(light, 0, 0) >> 16 & 255));
    { // A green or blue screen, against the definition.
        for (const double removed : {.01, .5, 1.}) {
            const auto part = [&] { return Rational(std::llround(removed * 100), 100); };
            for (int which = 0; which < 3; ++which) {
                Grade grade;
                if (which != 1) grade.noGreen = part();
                if (which != 0) grade.noBlue = part();
                const Image got = graded(picture, grade);
                CHECK(got.transparent);
                for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
                    const std::uint32_t was = picture.pixels[i], now = got.pixels[i];
                    const double r = (was >> 16 & 255) / 255., g = (was >> 8 & 255) / 255., b = (was & 255) / 255., h = .42 - .4 * removed;
                    const double more = std::max({0., which != 1 ? g - std::max(r, b) : 0, which != 0 ? b - std::max(r, g) : 0});
                    CHECK(std::abs((was >> 24) * std::clamp((h - more) / (h * .75), 0., 1.) - (now >> 24)) < 1.6);
                    CHECK((now >> 16 & 255) == (was >> 16 & 255));
                    CHECK((now >> 8 & 255) == (which != 1 ? std::min(was >> 8 & 255, std::max(was >> 16 & 255, was & 255)) : was >> 8 & 255));
                    CHECK((now & 255) == (which != 0 ? std::min(was & 255, std::max(was >> 16 & 255, was >> 8 & 255)) : was & 255));
                }
            }
        }
        // Usual screens go, in light and in shadow. Skin, gray and white stay.
        const Grade half{{}, {}, {}, {}, Rational(1, 2), Rational(1, 2)};
        for (const std::uint32_t gone : {0xff00b140u, 0xff3c8c50u, 0xff2850b4u}) CHECK(at(graded(plain(1, 1, gone), half), 0, 0) >> 24 < 26);
        for (const std::uint32_t kept : {0xffffffffu, 0xff808080u, 0xffe0ac90u, 0xff5c3a28u, 0xff000000u}) CHECK(at(graded(plain(1, 1, kept), half), 0, 0) == kept);
        // What lies below shows, and the edge has no green light.
        const Image back = plain(4, 4, 0xffc02010), front = graded(plain(4, 4, 0xff00b140), half);
        CHECK(!covers({&front, {}}, 4, 4));
        CHECK(at(compose(std::array{Drawing{&back, {}}, Drawing{&front, {}}}, 4, 4), 2, 2) == 0xffc02010);
    }
    const Image large = noise(1920, 1080, random);
    std::vector<double> times;
    for (int i = 0; i < 21; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const Image done = graded(large, {Rational(1, 2), Rational(1, 4), Rational(1, 4), Rational(1, 4)});
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        CHECK(done.pixels.size() == large.pixels.size());
    }
    std::ranges::sort(times);
    std::printf("Colors: 1920 x 1080 in %.1f ms, the median of 21 (%.1f to %.1f)\n", times[10], times.front(), times.back());
}

// Every row once, also when several pictures are drawn at the same time.
void rowsAreShared() {
    std::vector<std::jthread> callers;
    std::atomic<int> wrong = 0, most = 0;
    for (int caller = 0; caller < 4; ++caller)
        callers.emplace_back([&] {
            for (int round = 0; round < 300; ++round) {
                const int height = 1 + round * 7 % 400, workers = 1 + round % 8;
                std::vector<int> seen(static_cast<std::size_t>(height)); // each row belongs to one thread
                std::vector<std::atomic<int>> inside(static_cast<std::size_t>(workers));
                forRows(height, workers, [&](int y, int worker) {
                    if (worker < 0 || worker >= workers || inside[static_cast<std::size_t>(worker)]++ != 0) ++wrong;
                    if (worker > most) most = worker;
                    ++seen[static_cast<std::size_t>(y)];
                    if (round % 50 == 0 && y % 16 == 0) std::this_thread::sleep_for(std::chrono::milliseconds{1}); // so that the others get some. Less does not wait at all here
                    --inside[static_cast<std::size_t>(worker)];
                });
                if (!std::ranges::all_of(seen, [](int times) { return times == 1; })) ++wrong;
            }
        });
    callers.clear();
    std::printf("Rows: shared by up to %d threads\n", most + 1);
    CHECK(wrong == 0 && (most > 0 || std::thread::hardware_concurrency() < 2));
    // What fails on the calling thread arrives there, after the others have ended.
    std::atomic<int> busy = 0, helped = 0;
    for (int round = 0; round < 50; ++round) {
        bool caught = false;
        try {
            runTogether(8, [&](int worker) {
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
                if (worker == 0) throw std::runtime_error("row");
                ++busy;
                ++helped;
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
                --busy;
            });
        } catch (const std::runtime_error&) {
            caught = true;
        }
        CHECK(caught && busy == 0);
    }
    std::printf("Helped %d times in 50 calls\n", helped.load());
    CHECK(helped > 0 || std::thread::hardware_concurrency() < 2);
    int left = 0;
    forRows(5, 1, [&](int, int) { ++left; });
    CHECK(left == 5);
}

int main() {
    rowsAreShared();
    colors();
    curves();
    std::mt19937 random(1);
    // Nothing is black, and a picture of the right size is not touched.
    CHECK(compose({}, 6, 4).pixels == plain(6, 4, black).pixels);
    const Image picture = noise(64, 36, random);
    CHECK(one(picture, {}, 64, 36).pixels == picture.pixels);
    const Image high = plain(18, 36, white);

    // Fitted and centred, with black on the sides.
    const Image pillar = one(high, {}, 64, 36);
    for (int x = 0; x < 64; ++x) CHECK(at(pillar, x, 20) == (x >= 23 && x < 41 ? white : black));
    CHECK(covers({&picture, {}}, 64, 36) && !covers({&high, {}}, 64, 36));

    // A quarter in the top right corner.
    Placement corner;
    corner.scale = Rational(1, 4);
    corner.x = Rational(3, 8);
    corner.y = Rational(-3, 8);
    const Image inset = plain(16, 9, white);
    const Image placed = one(inset, corner, 64, 36);
    for (int y = 0; y < 36; ++y)
        for (int x = 0; x < 64; ++x) CHECK(at(placed, x, y) == (x >= 48 && y < 9 ? white : black));

    // A crop hides the sides and moves nothing.
    Placement crop;
    crop.left = Rational(1, 4);
    crop.bottom = Rational(1, 3);
    const Image cropped = one(picture, crop, 64, 36);
    for (int y = 0; y < 36; ++y)
        for (int x = 0; x < 64; ++x) CHECK(at(cropped, x, y) == (x >= 16 && y < 24 ? at(picture, x, y) : black));
    CHECK(!covers({&picture, crop}, 64, 36));

    // Each pixel of a transparent picture has its own opacity, on top of the common one.
    Image glass = plain(64, 36, 0x00ffffff);
    glass.transparent = true;
    glass.pixels[0] = white;
    glass.pixels[1] = 0x80ffffff;
    const auto through = [&](Placement place) { return compose(std::array{Drawing{&picture, {}}, Drawing{&glass, place}}, 64, 36); };
    const Image seen = through({});
    CHECK(at(seen, 0, 0) == white && std::equal(seen.pixels.begin() + 2, seen.pixels.end(), picture.pixels.begin() + 2));
    Placement whole, part;
    whole.opacity = Rational(128, 255);
    part.opacity = Rational(1, 2);
    const Image sheet = plain(64, 36, white);
    CHECK(at(seen, 1, 0) == at(compose(std::array{Drawing{&picture, {}}, Drawing{&sheet, whole}}, 64, 36), 1, 0));
    CHECK(at(through(part), 0, 0) == at(compose(std::array{Drawing{&picture, {}}, Drawing{&sheet, part}}, 64, 36), 0, 0));
    CHECK(!covers({&glass, {}}, 64, 36));

    // Every blend shows what is below, and has a color that changes nothing.
    for (const Blend blend : {Blend::Screen, Blend::Add, Blend::Multiply, Blend::Overlay}) {
        CHECK(!covers({&picture, {}, Rational{1}, {}, blend}, 64, 36));
        const Image nothing = plain(64, 36, blend == Blend::Multiply ? white : black);
        const Image same = compose(std::array{Drawing{&picture, {}}, Drawing{&nothing, {}, Rational{1}, {}, blend}}, 64, 36);
        CHECK((same.pixels == picture.pixels) == (blend != Blend::Overlay));
        // The transparent part of a picture changes nothing either.
        const Image veiled = compose(std::array{Drawing{&picture, {}}, Drawing{&glass, {}, Rational{1}, {}, blend}}, 64, 36);
        CHECK(std::equal(veiled.pixels.begin() + 2, veiled.pixels.end(), picture.pixels.begin() + 2));
    }

    // Enlarged and cropped to its middle, it covers the canvas again.
    Placement zoom;
    zoom.scale = Rational{2};
    CHECK(covers({&picture, zoom}, 64, 36));
    zoom.left = zoom.right = zoom.top = zoom.bottom = Rational(1, 4);
    CHECK(covers({&picture, zoom}, 64, 36));
    zoom.opacity = Rational(99, 100);
    CHECK(!covers({&picture, zoom}, 64, 36));

    // A cover changes only its rectangle, and nothing from outside gets in.
    {
        const auto hide = [](const Image& below, Cover cover, Placement place = {}) {
            return compose(std::array{Drawing{&below, {}}, Drawing{nullptr, place, Rational{1}, cover}}, below.width, below.height);
        };
        const auto inside = [](int x, int y) { return x >= 100 && x < 260 && y >= 20 && y < 100; }; // 160 x 80 of 400 x 200
        Placement aside;
        aside.x = Rational(-1, 20);
        aside.y = Rational(-1, 5);
        const Cover box{Rational(2, 5), Rational(2, 5), Rational{0}};
        Image text = noise(400, 200, random);
        const Image solid = hide(text, box, aside);
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 400; ++x) CHECK(at(solid, x, y) == (inside(x, y) ? black : at(text, x, y)));
        for (const int blur : {1, 20, 50}) { // in 200ths of the height, so in pixels
            const Cover soft{box.width, box.height, Rational(blur, 200)};
            Image other = text;
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 400; ++x)
                    if (!inside(x, y)) other.pixels[static_cast<std::size_t>(y * 400 + x)] = white;
            const Image a = hide(text, soft, aside), b = hide(other, soft, aside);
            double light = 0, before = 0;
            int least = 255, most = 0;
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 400; ++x) {
                    CHECK(inside(x, y) ? at(a, x, y) == at(b, x, y) : at(a, x, y) == at(text, x, y));
                    if (!inside(x, y)) continue;
                    light += toLight((at(a, x, y) & 255) / 255.);
                    before += toLight((at(text, x, y) & 255) / 255.);
                    least = std::min(least, static_cast<int>(at(a, x, y) & 255));
                    most = std::max(most, static_cast<int>(at(a, x, y) & 255));
                }
            std::printf("blur %d: %d to %d, light %.4f of %.4f\n", blur, least, most, light / 12800, before / 12800);
            CHECK(std::abs(light / before - 1) < .02 && (blur == 1 || most - least < 60) && (blur != 50 || most - least < 30));
        }
        // One bright column spreads as far as the strength says, and evenly to both sides.
        Image line = plain(400, 200, black);
        for (int y = 0; y < 200; ++y) line.pixels[static_cast<std::size_t>(y * 400 + 200)] = white;
        const Image spread = hide(line, {Rational{1}, Rational{1}, Rational(1, 5)});
        CHECK((at(spread, 200, 100) & 255) > 20 && (at(spread, 180, 100) & 255) > 5 && at(spread, 155, 100) == black && at(spread, 245, 100) == black);
        for (int away = 5; away < 40; away += 5) CHECK(std::abs(static_cast<int>(at(spread, 200 - away, 100) & 255) - static_cast<int>(at(spread, 200 + away, 100) & 255)) <= 6);
        // What lies above stays sharp, and half an opacity hides half.
        const Image above = compose(std::array{Drawing{&text, {}}, Drawing{nullptr, {}, Rational{1}, box}, Drawing{&text, {}}}, 400, 200);
        CHECK(above.pixels == text.pixels);
        Placement faint;
        faint.opacity = Rational(1, 2);
        const Image sheetOf = plain(400, 200, white);
        CHECK(at(hide(sheetOf, box, faint), 200, 100) == at(one(sheetOf, faint, 400, 200), 200, 100));
        // In a crossfade, each side is drawn over the same background.
        const Image mixture = compose(std::array{Drawing{&sheetOf, {}}, Drawing{nullptr, {}, Rational{1}, box}, Drawing{&sheetOf, {}, Rational(1, 2)}}, 400, 200);
        CHECK(at(mixture, 200, 100) == at(one(sheetOf, faint, 400, 200), 200, 100) && at(mixture, 5, 5) == white);
        CHECK(!covers({nullptr, {}, Rational{1}, {Rational{1}, Rational{1}, Rational{0}}}, 400, 200));
    }

    // Half of the light of white is code 188, not 128.
    Placement half;
    half.opacity = Rational(1, 2);
    CHECK(at(one(plain(64, 36, white), half, 64, 36), 5, 5) == 0xffbcbcbc);
    // The same picture over itself stays exactly the same.
    for (int percent = 0; percent <= 100; percent += 7) {
        Placement place;
        place.opacity = Rational(percent, 100);
        const std::array twice{Drawing{&picture, {}}, Drawing{&picture, place}};
        CHECK(compose(twice, 64, 36).pixels == picture.pixels);
    }
    // The order matters.
    const Image red = plain(64, 36, 0xffff0000);
    const std::array over{Drawing{&red, {}}, Drawing{&inset, corner}}, under{Drawing{&inset, corner}, Drawing{&red, {}}};
    CHECK(at(compose(over, 64, 36), 60, 2) == white && at(compose(under, 64, 36), 60, 2) == 0xffff0000);

    // A crossfade mixes two finished pictures, whatever their size and opacity.
    {
        std::mt19937 noisy(3);
        const Image below = noise(64, 36, noisy), first = noise(20, 20, noisy), second = noise(30, 12, noisy);
        Placement left, right;
        left.x = Rational(-1, 5);
        left.opacity = Rational(4, 5);
        right.x = Rational(1, 5);
        for (const int percent : {1, 30, 50, 99}) {
            const std::array pair{Drawing{&below, {}}, Drawing{&first, left}, Drawing{&second, right, Rational(percent, 100)}, Drawing{&inset, corner}};
            const std::array a{Drawing{&below, {}}, Drawing{&first, left}}, b{Drawing{&below, {}}, Drawing{&second, right}};
            const Image got = compose(pair, 64, 36), from = compose(a, 64, 36), to = compose(b, 64, 36);
            for (int y = 0; y < 36; ++y)
                for (int x = 0; x < 64; ++x)
                    for (int shift = 0; shift < 24; shift += 8) {
                        const auto code = [&](const Image& image) { return static_cast<double>(at(image, x, y) >> shift & 255); };
                        const double light = toLight(code(from) / 255) * (1 - percent / 100.) + toLight(code(to) / 255) * percent / 100;
                        CHECK(x >= 48 && y < 9 ? code(got) == 255 : std::abs(code(got) - 255 * toCode(light)) < .6);
                    }
        }
    }

    turned(random);
    edges(random);

    // A wipe is one side of its soft edge the first result, and on the other side the second.
    for (const auto& [width, height] : {std::pair{64, 36}, std::pair{1300, 900}})
        for (const Drawing::Wipe wipe : {Drawing::Wipe::Right, Drawing::Wipe::Left, Drawing::Wipe::Down, Drawing::Wipe::Up})
            for (const int percent : {0, 3, 50, 77, 99}) {
                const Image below = noise(width, height, random), first = noise(width, height, random), second = noise(width / 2, height, random);
                Placement faint, aside;
                faint.opacity = Rational(3, 5);
                aside.x = Rational(1, 9);
                const Cover box{Rational(1, 2), Rational(1, 2), Rational{0}};
                for (const bool covered : {false, true}) {
                    const Drawing one{&first, faint}, other = covered ? Drawing{nullptr, aside, Rational{1}, box} : Drawing{&second, aside};
                    Drawing entering = other;
                    entering.share = Rational(percent, 100);
                    entering.wipe = wipe;
                    const Image got = compose(std::array{Drawing{&below, {}}, one, entering}, width, height);
                    const Image from = compose(std::array{Drawing{&below, {}}, one}, width, height), to = compose(std::array{Drawing{&below, {}}, other}, width, height);
                    int complete = 0;
                    for (int y = 0; y < height; ++y)
                        for (int x = 0; x < width; ++x) {
                            const double across = (x + .5) / width, down = (y + .5) / height;
                            const double passed = wipe == Drawing::Wipe::Right ? across : wipe == Drawing::Wipe::Left ? 1 - across : wipe == Drawing::Wipe::Down ? down : 1 - down;
                            const double share = std::clamp((percent / 100. * 1.02 - passed) / .02, 0., 1.);
                            if (share == 0 || share == 1) {
                                CHECK(at(got, x, y) == at(share == 1 ? to : from, x, y));
                                complete += share == 1;
                                continue;
                            }
                            for (int shift = 0; shift < 24; shift += 8) {
                                const auto code = [&](const Image& image) { return static_cast<double>(at(image, x, y) >> shift & 255); };
                                const double light = toLight(code(from) / 255) * (1 - share) + toLight(code(to) / 255) * share;
                                CHECK(std::abs(code(got) - 255 * toCode(light)) < .6);
                            }
                        }
                    CHECK(std::abs(static_cast<double>(complete) / (width * height) - std::max(0., percent * .0102 - .02)) < .03);
                }
            }

    // The same on a canvas that is large enough for several threads.
    for (int round = 0; round < 5; ++round) {
        const int width = 1500, height = 1001;
        const Image below = noise(width, height, random), first = noise(width, height, random), second = noise(width, height, random);
        Placement faint;
        faint.opacity = Rational(3, 5);
        const std::array pair{Drawing{&below, {}}, Drawing{&first, faint}, Drawing{&second, faint, Rational(1, 4)}};
        const Image got = compose(pair, width, height);
        for (std::size_t i = 0; i < got.pixels.size(); ++i) {
            const auto light = [&](const Image& image) { return toLight(static_cast<double>(image.pixels[i] & 255) / 255); };
            const double want = light(below) * 0.4 + (light(first) * 0.75 + light(second) * 0.25) * 0.6;
            const double least = toLight((static_cast<double>(got.pixels[i] & 255) - 1.6) / 255), most = toLight((static_cast<double>(got.pixels[i] & 255) + 1.6) / 255);
            CHECK(want >= least && want <= most && got.pixels[i] >> 24 == 255);
        }
    }

    // One pixel wide, so it keeps its width, but it is still smoothed in height.
    Image thin = plain(1, 20, black);
    for (std::uint32_t y = 0; y < 20; ++y) thin.pixels[y] |= y * 10;
    const Image taller = one(thin, {}, 64, 30);
    for (int y = 0; y < 30; ++y) CHECK(std::abs((at(taller, 32, y) & 255) - 10 * std::clamp((y + 0.5) * 20 / 30 - 0.5, 0.0, 19.0)) < 1);

    // Sizes that were rounded separately leave no black line. A picture is never
    // decoded larger than its box.
    for (const auto& [w, h] : {std::pair{64, 35}, {63, 36}}) {
        const Image close = plain(w, h, white);
        CHECK(covers({&close, {}}, 64, 36) && one(close, {}, 64, 36).pixels == plain(64, 36, white).pixels);
    }
    // Far outside, tiny or huge.
    Placement away;
    away.x = Rational{100};
    CHECK(one(picture, away, 64, 36).pixels == plain(64, 36, black).pixels);
    away = {};
    away.scale = Rational(1, 1'000'000);
    CHECK(one(picture, away, 64, 36).pixels == plain(64, 36, black).pixels);
    away.scale = Rational{100};
    CHECK(covers({&picture, away}, 64, 36));
    std::printf("%d values match the definition\n", compareWithDefinition());
}
