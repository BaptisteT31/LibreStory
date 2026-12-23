// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/compose.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace librestory {
namespace {

double real(const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); }

// sRGB codes and light in 16 bits. Every code survives the round trip.
struct Curve {
    std::array<std::uint16_t, 256> light{};
    std::array<std::uint8_t, 65536> code{};

    Curve() {
        for (std::size_t i = 0; i < light.size(); ++i) {
            const double c = static_cast<double>(i) / 255;
            light[i] = static_cast<std::uint16_t>(65535 * (c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4)) + 0.5);
        }
        for (std::size_t i = 0; i < code.size(); ++i) {
            const double l = static_cast<double>(i) / 65535;
            code[i] = static_cast<std::uint8_t>(255 * (l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1 / 2.4) - 0.055) + 0.5);
        }
    }
};

// One direction of a drawing, in canvas pixels.
struct Side {
    double start;    // of the whole picture, also of its hidden part
    double size;
    int first, last; // drawn pixels, half-open
    bool exact;      // one picture pixel per canvas pixel

    Side(int pixels, int canvas, double wanted, double offset, double before, double after) {
        exact = std::abs(wanted - pixels) <= 1;
        size = exact ? pixels : wanted;
        start = (canvas - size) / 2 + offset * canvas;
        if (exact) start = std::floor(start + 0.5);
        // Two sizes rounded separately can differ by one. That must not leave a line.
        const bool fills = std::abs(wanted - canvas) <= 1 && offset == 0;
        const double low = fills ? before * canvas : start + before * size;
        const double high = fills ? canvas - after * canvas : start + size - after * size;
        // A pixel belongs to the picture if its centre does.
        const auto pixel = [&](double edge) { return static_cast<int>(std::ceil(std::clamp(edge, 0.0, double(canvas)) - 0.5)); };
        first = pixel(low);
        last = pixel(high);
    }
};

struct Area {
    Side x, y;
};

Area area(const Drawing& drawing, int width, int height) {
    const Image& picture = *drawing.picture;
    const Placement& place = drawing.placement;
    const double scale = real(place.scale) * std::min(double(width) / picture.width, double(height) / picture.height);
    return {{picture.width, width, picture.width * scale, real(place.x), real(place.left), real(place.right)},
            {picture.height, height, picture.height * scale, real(place.y), real(place.top), real(place.bottom)}};
}

// The two picture pixels around a canvas pixel, and the share of the second in 256ths.
struct Tap {
    std::size_t a, b;
    std::uint32_t share;
};

std::vector<Tap> taps(const Side& side, int pixels) {
    std::vector<Tap> result;
    result.reserve(static_cast<std::size_t>(std::max(0, side.last - side.first)));
    const double last = pixels - 1;
    for (int i = side.first; i < side.last; ++i) {
        const double at = std::clamp((i + 0.5 - side.start) * pixels / side.size - 0.5, 0.0, last);
        const double low = std::floor(at);
        result.push_back({static_cast<std::size_t>(low), static_cast<std::size_t>(std::min(low + 1, last)),
                          static_cast<std::uint32_t>((at - low) * 256 + 0.5)});
    }
    return result;
}

std::uint32_t between(std::uint32_t a, std::uint32_t b, std::uint32_t share) {
    // Two channels at a time, with room for eight more bits each.
    const std::uint32_t odd = 0x00ff00ff;
    const auto half = [&](std::uint32_t p, std::uint32_t q) { return ((p & odd) * (256 - share) + (q & odd) * share + 0x00800080) >> 8 & odd; };
    return half(a, b) | half(a >> 8, b >> 8) << 8;
}

std::uint32_t mixed(const Curve& curve, std::uint32_t below, std::uint32_t above, std::uint32_t opacity) {
    std::uint32_t result = 0xff000000;
    for (int shift = 0; shift < 24; shift += 8) {
        const std::uint64_t light = std::uint64_t{curve.light[below >> shift & 255]} * (65536 - opacity) +
                                    std::uint64_t{curve.light[above >> shift & 255]} * opacity;
        result |= std::uint32_t{curve.code[(light + 32768) >> 16]} << shift;
    }
    return result;
}

// A drawing with everything that all of its rows share.
struct Ready {
    const Image* picture;
    int first = 0, top = 0; // canvas pixel of the first column and row
    bool exact = false;
    std::uint32_t opacity, share;
    std::vector<Tap> columns, rows;

    Ready(const Drawing& drawing, int width, int height)
        : picture(drawing.picture), opacity(static_cast<std::uint32_t>(real(drawing.placement.opacity) * 65536 + 0.5)),
          share(static_cast<std::uint32_t>(real(drawing.share) * 65536 + 0.5)) {
        const auto [x, y] = area(drawing, width, height);
        if (opacity == 0 || x.first >= x.last || y.first >= y.last) return;
        first = x.first;
        top = y.first;
        exact = x.exact && y.exact;
        columns = taps(x, picture->width);
        rows = taps(y, picture->height);
    }

    // Draws over one row of the canvas.
    void draw(const Curve& curve, int y, std::uint32_t* row) const {
        if (y < top || y - top >= static_cast<int>(rows.size())) return;
        const auto stride = static_cast<std::size_t>(picture->width);
        const Tap& r = rows[static_cast<std::size_t>(y - top)];
        const std::uint32_t* a = picture->pixels.data() + r.a * stride;
        const std::uint32_t* b = picture->pixels.data() + r.b * stride;
        std::uint32_t* out = row + first;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const Tap& c = columns[i];
            const std::uint32_t pixel = exact ? a[c.a] : between(between(a[c.a], a[c.b], c.share), between(b[c.a], b[c.b], c.share), r.share);
            if (picture->transparent) {
                const std::uint32_t part = (opacity * (pixel >> 24) + 127) / 255;
                if (part) out[i] = mixed(curve, out[i], pixel, part);
                continue;
            }
            out[i] = opacity == 65536 ? pixel | 0xff000000 : mixed(curve, out[i], pixel, opacity);
        }
    }
};

// Calls work(row, worker) for every row, on several threads if that is worth it.
// ponytail: starts its threads for each picture. Keep a pool when profiles show it.
template <class Work>
void forRows(int rows, int workers, const Work& work) {
    constexpr int together = 16;
    std::atomic<int> next = 0;
    const auto run = [&](int worker) {
        for (int from; (from = next.fetch_add(together)) < rows;)
            for (int y = from; y < std::min(from + together, rows); ++y) work(y, worker);
    };
    std::vector<std::jthread> others;
    others.reserve(static_cast<std::size_t>(workers));
    try {
        for (int i = 1; i < workers; ++i) others.emplace_back(run, i);
    } catch (const std::system_error&) {
        // Fewer threads do the same work.
    }
    run(0);
}

} // namespace

bool covers(const Drawing& drawing, int width, int height) {
    const auto [x, y] = area(drawing, width, height);
    return !drawing.picture->transparent && drawing.placement.opacity == Rational{1} && x.first == 0 && y.first == 0 && x.last == width && y.last == height;
}

Image compose(std::span<const Drawing> drawings, int width, int height) {
    if (width <= 0 || height <= 0) throw std::invalid_argument("A canvas needs a size");
    static const Curve curve;
    std::vector<Ready> ready;
    ready.reserve(drawings.size());
    for (const auto& drawing : drawings) ready.emplace_back(drawing, width, height);
    const auto columns = static_cast<std::size_t>(width);
    const std::size_t pixels = columns * static_cast<std::size_t>(height);
    Image canvas{width, height, {}};
    canvas.pixels.assign(pixels, 0xff000000);
    const int workers = static_cast<int>(std::min<std::size_t>(pixels / 200'000 + 1, std::clamp(std::thread::hardware_concurrency(), 1u, 8u)));
    // One row for each worker: the background of the first picture of a crossfade.
    std::vector<std::uint32_t> backgrounds(columns * static_cast<std::size_t>(workers));
    forRows(height, workers, [&](int y, int worker) {
        std::uint32_t* const row = canvas.pixels.data() + static_cast<std::size_t>(y) * columns;
        std::uint32_t* const background = backgrounds.data() + static_cast<std::size_t>(worker) * columns;
        for (std::size_t i = 0; i < ready.size(); ++i) {
            if (i + 1 < ready.size() && drawings[i + 1].share < Rational{1}) std::copy_n(row, columns, background);
            if (i == 0 || drawings[i].share >= Rational{1}) {
                ready[i].draw(curve, y, row);
                continue;
            }
            ready[i].draw(curve, y, background);
            for (std::size_t x = 0; x < columns; ++x) row[x] = mixed(curve, row[x], background[x], ready[i].share);
        }
    });
    return canvas;
}

} // namespace librestory
