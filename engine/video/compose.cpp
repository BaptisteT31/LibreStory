// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/compose.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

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

void draw(const Curve& curve, const Drawing& drawing, Image& canvas) {
    const Image& picture = *drawing.picture;
    const auto [x, y] = area(drawing, canvas.width, canvas.height);
    const auto opacity = static_cast<std::uint32_t>(real(drawing.placement.opacity) * 65536 + 0.5);
    if (opacity == 0 || x.first >= x.last || y.first >= y.last) return;
    const auto columns = taps(x, picture.width);
    const auto rows = taps(y, picture.height);
    const auto stride = static_cast<std::size_t>(picture.width);
    for (std::size_t j = 0; j < rows.size(); ++j) {
        const std::uint32_t* a = picture.pixels.data() + rows[j].a * stride;
        const std::uint32_t* b = picture.pixels.data() + rows[j].b * stride;
        std::uint32_t* out = canvas.pixels.data() + (static_cast<std::size_t>(y.first) + j) * static_cast<std::size_t>(canvas.width) + x.first;
        if (x.exact && y.exact && opacity == 65536) {
            for (std::size_t i = 0; i < columns.size(); ++i) out[i] = a[columns[i].a];
            continue;
        }
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const Tap& c = columns[i];
            const std::uint32_t pixel = between(between(a[c.a], a[c.b], c.share), between(b[c.a], b[c.b], c.share), rows[j].share);
            out[i] = opacity == 65536 ? pixel | 0xff000000 : mixed(curve, out[i], pixel, opacity);
        }
    }
}

} // namespace

bool covers(const Drawing& drawing, int width, int height) {
    const auto [x, y] = area(drawing, width, height);
    return drawing.placement.opacity == Rational{1} && x.first == 0 && y.first == 0 && x.last == width && y.last == height;
}

Image compose(std::span<const Drawing> drawings, int width, int height) {
    if (width <= 0 || height <= 0) throw std::invalid_argument("A canvas needs a size");
    static const Curve curve;
    Image canvas{width, height, {}};
    canvas.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0xff000000);
    Image background; // of the first picture of a crossfade
    for (std::size_t i = 0; i < drawings.size(); ++i) {
        if (i + 1 < drawings.size() && drawings[i + 1].share < Rational{1}) background = canvas;
        if (i == 0 || drawings[i].share >= Rational{1}) {
            draw(curve, drawings[i], canvas);
            continue;
        }
        draw(curve, drawings[i], background);
        const auto share = static_cast<std::uint32_t>(real(drawings[i].share) * 65536 + 0.5);
        for (std::size_t at = 0; at < canvas.pixels.size(); ++at)
            canvas.pixels[at] = mixed(curve, canvas.pixels[at], background.pixels[at], share);
    }
    return canvas;
}

} // namespace librestory
