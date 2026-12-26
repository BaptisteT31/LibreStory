// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/compose.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "engine/video/rows.hpp"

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

// Of a turn in degrees.
struct Turn {
    double cosine, sine;

    explicit Turn(const Rational& degrees) {
        const double angle = std::remainder(real(degrees), 360.) * std::numbers::pi / 180;
        cosine = std::cos(angle);
        sine = std::sin(angle);
    }
    explicit operator bool() const { return cosine != 1; }
};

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

// On coded values from 0 to 1, with a below and b above:
//   Screen    1 - (1 - a)(1 - b), so black changes nothing
//   Add       a + b, up to 1
//   Multiply  a * b, so white changes nothing
//   Overlay   Multiply where it is dark below and Screen where it is light, twice as strong
template <Blend blend>
std::uint32_t blended(std::uint32_t below, std::uint32_t above) {
    if constexpr (blend == Blend::Normal) return above;
    const auto part = [](std::uint32_t product) { return (product + 127) / 255; };
    std::uint32_t result = above & 0xff000000;
    for (int shift = 0; shift < 24; shift += 8) {
        const std::uint32_t a = below >> shift & 255, b = above >> shift & 255;
        std::uint32_t code = 0;
        if constexpr (blend == Blend::Screen) code = 255 - part((255 - a) * (255 - b));
        else if constexpr (blend == Blend::Add) code = std::min(255u, a + b);
        else if constexpr (blend == Blend::Multiply) code = part(a * b);
        else code = a < 128 ? part(2 * a * b) : 255 - part(2 * (255 - a) * (255 - b));
        result |= code << shift;
    }
    return result;
}

// A drawing with everything that all of its rows share.
struct Ready {
    const Image* picture;
    int first = 0, top = 0; // canvas pixel of the first column and row
    bool exact = false;
    std::uint32_t opacity;
    Blend blend;
    std::vector<Tap> columns, rows;
    bool mirrored;
    Turn turn;
    Edge edge;
    double radius = 0, line = 0; // of the corners and of the border, in canvas pixels
    int last = 0, bottom = 0;  // of what drawTurned() draws, half-open
    double middleX = 0, middleY = 0, scale = 1;
    double left = 0, right = 0, up = 0, down = 0; // its visible part from its middle, in canvas pixels

    Ready(const Drawing& drawing, int width, int height)
        : picture(drawing.picture), opacity(static_cast<std::uint32_t>(real(drawing.placement.opacity) * 65536 + 0.5)),
          blend(drawing.blend), mirrored(drawing.mirrored), turn(drawing.placement.turn), edge(drawing.edge) {
        if (turn || edge) {
            prepare(drawing.placement, width, height);
            return;
        }
        const auto [x, y] = area(drawing, width, height);
        if (opacity == 0 || x.first >= x.last || y.first >= y.last) return;
        first = x.first;
        top = y.first;
        exact = x.exact && y.exact;
        columns = taps(x, picture->width);
        if (mirrored)
            for (Tap& tap : columns) {
                tap.a = static_cast<std::size_t>(picture->width) - 1 - tap.a;
                tap.b = static_cast<std::size_t>(picture->width) - 1 - tap.b;
            }
        rows = taps(y, picture->height);
    }

    void prepare(const Placement& place, int width, int height) {
        scale = real(place.scale) * std::min(double(width) / picture->width, double(height) / picture->height);
        middleX = width * (.5 + real(place.x));
        middleY = height * (.5 + real(place.y));
        const double wide = picture->width * scale, tall = picture->height * scale;
        left = wide * (real(place.left) - .5);
        right = wide * (.5 - real(place.right));
        up = tall * (real(place.top) - .5);
        down = tall * (.5 - real(place.bottom));
        radius = real(edge.round) * std::min(right - left, down - up) / 2;
        line = real(edge.border) * height;
        if (opacity == 0) return;
        const auto [low, high] = std::minmax({left * turn.cosine - up * turn.sine, right * turn.cosine - up * turn.sine,
                                              left * turn.cosine - down * turn.sine, right * turn.cosine - down * turn.sine});
        const auto [least, most] = std::minmax({left * turn.sine + up * turn.cosine, right * turn.sine + up * turn.cosine,
                                                left * turn.sine + down * turn.cosine, right * turn.sine + down * turn.cosine});
        const auto pixel = [](double at, int canvas) { return static_cast<int>(std::clamp(at, 0., double(canvas))); };
        first = pixel(middleX + low - 1, width);
        last = pixel(middleX + high + 2, width);
        top = pixel(middleY + least - 1, height);
        bottom = pixel(middleY + most + 2, height);
    }

    // How far a point is inside the rounded edge.
    double inside(double u, double v) const {
        const double x = std::abs(u - (left + right) / 2) - (right - left) / 2 + radius, y = std::abs(v - (up + down) / 2) - (down - up) / 2 + radius;
        return radius - std::hypot(std::max(x, 0.), std::max(y, 0.)) - std::min(std::max(x, y), 0.);
    }

    // A turned picture, or one with an edge. A pixel at the edge is covered in part, which
    // smooths it.
    template <Blend how>
    void drawTurned(const Curve& curve, int y, std::uint32_t* row) const {
        if (y < top || y >= bottom) return;
        const double dy = y + .5 - middleY;
        const auto stride = static_cast<std::size_t>(picture->width);
        for (int x = first; x < last; ++x) {
            const double dx = x + .5 - middleX;
            const double u = dx * turn.cosine + dy * turn.sine, v = dy * turn.cosine - dx * turn.sine;
            const double depth = edge ? inside(u, v) : 0;
            const double covered = edge ? std::clamp(depth + .5, 0., 1.)
                                        : std::clamp(std::min(u - left, right - u) + .5, 0., 1.) * std::clamp(std::min(v - up, down - v) + .5, 0., 1.);
            if (covered == 0) continue;
            const double across = std::clamp((mirrored ? -u : u) / scale + (picture->width - 1) / 2., 0., picture->width - 1.);
            const double along = std::clamp(v / scale + (picture->height - 1) / 2., 0., picture->height - 1.);
            const auto column = static_cast<std::size_t>(across), above = static_cast<std::size_t>(along);
            const std::size_t next = std::min(column + 1, stride - 1), below = std::min(above + 1, static_cast<std::size_t>(picture->height) - 1);
            const auto share = static_cast<std::uint32_t>((across - static_cast<double>(column)) * 256 + .5);
            const std::uint32_t *a = picture->pixels.data() + above * stride, *b = picture->pixels.data() + below * stride;
            std::uint32_t pixel = between(between(a[column], a[next], share), between(b[column], b[next], share),
                                          static_cast<std::uint32_t>((along - static_cast<double>(above)) * 256 + .5));
            if (line > depth - .5 && line > 0) { // the border, which is there even if the picture is transparent
                const auto part = static_cast<std::uint32_t>(std::min(line - depth + .5, 1.) * 65536 + .5);
                const std::uint32_t seen = pixel >> 24;
                pixel = (mixed(curve, pixel, edge.color, part) & 0xffffff) | (seen + ((255 - seen) * part + 32768) / 65536) << 24;
            }
            pixel = blended<how>(row[x], pixel);
            const double alpha = picture->transparent ? (pixel >> 24) / 255. : 1.;
            const auto part = static_cast<std::uint32_t>(opacity * covered * alpha + .5);
            if (part == 65536) row[x] = pixel | 0xff000000;
            else if (part) row[x] = mixed(curve, row[x], pixel, part);
        }
    }

    // Draws over one row of the canvas.
    void draw(const Curve& curve, int y, std::uint32_t* row) const {
        switch (blend) {
        case Blend::Normal: return draw<Blend::Normal>(curve, y, row);
        case Blend::Screen: return draw<Blend::Screen>(curve, y, row);
        case Blend::Add: return draw<Blend::Add>(curve, y, row);
        case Blend::Multiply: return draw<Blend::Multiply>(curve, y, row);
        case Blend::Overlay: return draw<Blend::Overlay>(curve, y, row);
        }
    }

    template <Blend how>
    void draw(const Curve& curve, int y, std::uint32_t* row) const {
        if (turn || edge) return drawTurned<how>(curve, y, row);
        if (y < top || y - top >= static_cast<int>(rows.size())) return;
        const auto stride = static_cast<std::size_t>(picture->width);
        const Tap& r = rows[static_cast<std::size_t>(y - top)];
        const std::uint32_t* a = picture->pixels.data() + r.a * stride;
        const std::uint32_t* b = picture->pixels.data() + r.b * stride;
        std::uint32_t* out = row + first;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const Tap& c = columns[i];
            std::uint32_t pixel = exact ? a[c.a] : between(between(a[c.a], a[c.b], c.share), between(b[c.a], b[c.b], c.share), r.share);
            pixel = blended<how>(out[i], pixel);
            if (picture->transparent) {
                const std::uint32_t part = (opacity * (pixel >> 24) + 127) / 255;
                if (part) out[i] = mixed(curve, out[i], pixel, part);
                continue;
            }
            out[i] = opacity == 65536 ? pixel | 0xff000000 : mixed(curve, out[i], pixel, opacity);
        }
    }
};

// The share of the second picture of a crossfade at each pixel.
class Shares {
public:
    Shares(const Drawing& drawing, int width, int height)
        : wipe_(drawing.wipe), height_(height), share_(real(drawing.share)), all_(static_cast<std::uint32_t>(share_ * 65536 + 0.5)) {
        if (wipe_ == Drawing::Wipe::Right || wipe_ == Drawing::Wipe::Left)
            for (int x = 0; x < width; ++x) across_.push_back(at(x, width, wipe_ == Drawing::Wipe::Left));
    }
    // Mixes a row with that of the second picture.
    void mix(const Curve& curve, int y, std::uint32_t* row, const std::uint32_t* second, std::size_t columns) const {
        const bool same = across_.empty();
        const std::uint32_t whole = wipe_ == Drawing::Wipe::None || !same ? all_ : at(y, height_, wipe_ == Drawing::Wipe::Up);
        for (std::size_t x = 0; x < columns; ++x) {
            const std::uint32_t share = same ? whole : across_[x];
            if (share == 65536) row[x] = second[x];
            else if (share) row[x] = mixed(curve, row[x], second[x], share);
        }
    }

private:
    std::uint32_t at(int pixel, int count, bool back) const {
        constexpr double soft = .02;
        const double place = (pixel + .5) / count;
        return static_cast<std::uint32_t>(std::clamp((share_ * (1 + soft) - (back ? 1 - place : place)) / soft, 0., 1.) * 65536 + 0.5);
    }
    Drawing::Wipe wipe_;
    int height_;
    double share_;
    std::uint32_t all_;
    std::vector<std::uint32_t> across_;
};

using Light = std::array<float, 3>;

// The mean of 2 * reach + 1 values around each one. The first and last value repeat.
void smooth(Light* values, std::size_t count, std::size_t stride, int reach, std::vector<Light>& line) {
    line.resize(count);
    for (std::size_t i = 0; i < count; ++i) line[i] = values[i * stride];
    const auto at = [&](std::ptrdiff_t i) -> const Light& { return line[static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(i, 0, std::ssize(line) - 1))]; };
    std::array<double, 3> sum{};
    for (int i = -reach; i <= reach; ++i)
        for (std::size_t c = 0; c < 3; ++c) sum[c] += static_cast<double>(at(i)[c]);
    for (std::size_t i = 0; i < count; ++i) {
        const auto here = static_cast<std::ptrdiff_t>(i);
        for (std::size_t c = 0; c < 3; ++c) {
            values[i * stride][c] = static_cast<float>(sum[c] / (2 * reach + 1));
            sum[c] += static_cast<double>(at(here + reach + 1)[c]) - static_cast<double>(at(here - reach)[c]);
        }
    }
}

// Hides a rectangle of the canvas. A wide blur works on cells of several pixels, which
// is faster and leaves less to recover.
void hide(const Curve& curve, Image& canvas, const Drawing& drawing) {
    const Cover& cover = drawing.cover;
    const auto side = [](const Rational& part, int pixels, const Rational& offset) {
        const double wanted = real(part) * pixels;
        return Side(static_cast<int>(wanted + 0.5), pixels, wanted, real(offset), 0, 0);
    };
    const Side across = side(cover.width, canvas.width, drawing.placement.x), down = side(cover.height, canvas.height, drawing.placement.y);
    const auto opacity = static_cast<std::uint32_t>(real(drawing.placement.opacity) * 65536 + 0.5);
    const int width = across.last - across.first, height = down.last - down.first;
    if (width <= 0 || height <= 0 || opacity == 0) return;
    const int workers = workersFor(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    const auto row = [&](int y) {
        return canvas.pixels.data() + static_cast<std::size_t>(down.first + y) * static_cast<std::size_t>(canvas.width) + across.first;
    };
    if (cover.blur == Rational{0}) {
        forRows(height, workers, [&](int y, int) {
            for (std::uint32_t *pixel = row(y), *end = pixel + width; pixel != end; ++pixel) *pixel = mixed(curve, *pixel, 0xff000000, opacity);
        });
        return;
    }
    const double radius = std::max(1., real(cover.blur) * canvas.height);
    const int cell = std::max(1, static_cast<int>(radius / 9));
    const int reach = std::max(1, static_cast<int>(radius / (3 * cell) + 0.5)); // of each of three passes
    const auto columns = static_cast<std::size_t>((width + cell - 1) / cell), rows = static_cast<std::size_t>((height + cell - 1) / cell);
    std::vector<Light> cells(columns * rows);
    forRows(static_cast<int>(rows), workers, [&](int r, int) {
        const int top = r * cell, bottom = std::min(height, top + cell);
        for (std::size_t c = 0; c < columns; ++c) {
            const int left = static_cast<int>(c) * cell, right = std::min(width, left + cell);
            std::array<std::uint64_t, 3> sum{};
            for (int y = top; y < bottom; ++y)
                for (const std::uint32_t *pixel = row(y) + left, *end = row(y) + right; pixel != end; ++pixel)
                    for (std::size_t k = 0; k < 3; ++k) sum[k] += curve.light[*pixel >> (8 * k) & 255];
            for (std::size_t k = 0; k < 3; ++k)
                cells[static_cast<std::size_t>(r) * columns + c][k] = static_cast<float>(sum[k]) / static_cast<float>((right - left) * (bottom - top));
        }
    });
    std::vector<std::vector<Light>> lines(static_cast<std::size_t>(workers));
    forRows(static_cast<int>(rows), workers, [&](int r, int worker) {
        for (int pass = 0; pass < 3; ++pass) smooth(&cells[static_cast<std::size_t>(r) * columns], columns, 1, reach, lines[static_cast<std::size_t>(worker)]);
    });
    forRows(static_cast<int>(columns), workers, [&](int c, int worker) {
        for (int pass = 0; pass < 3; ++pass) smooth(&cells[static_cast<std::size_t>(c)], rows, columns, reach, lines[static_cast<std::size_t>(worker)]);
    });
    // Back to pixels, between the middles of the cells.
    struct Between { std::size_t a, b; float share; };
    const auto between = [&](int pixel, std::size_t count) {
        const float at = std::clamp((static_cast<float>(pixel) + 0.5f) / static_cast<float>(cell) - 0.5f, 0.f, static_cast<float>(count - 1));
        const auto low = static_cast<std::size_t>(at);
        return Between{low, std::min(low + 1, count - 1), at - static_cast<float>(low)};
    };
    std::vector<Between> steps;
    for (int x = 0; x < width; ++x) steps.push_back(between(x, columns));
    forRows(height, workers, [&](int y, int) {
        const Between v = between(y, rows);
        const Light *a = &cells[v.a * columns], *b = &cells[v.b * columns];
        std::uint32_t* const out = row(y);
        for (int x = 0; x < width; ++x) {
            const Between& h = steps[static_cast<std::size_t>(x)];
            std::uint32_t color = 0xff000000;
            for (std::size_t k = 0; k < 3; ++k) {
                const float above = a[h.a][k] + (a[h.b][k] - a[h.a][k]) * h.share, below = b[h.a][k] + (b[h.b][k] - b[h.a][k]) * h.share;
                color |= std::uint32_t{curve.code[static_cast<std::size_t>(std::clamp(above + (below - above) * v.share + 0.5f, 0.f, 65535.f))]} << (8 * k);
            }
            out[x] = opacity == 65536 ? color : mixed(curve, out[x], color, opacity);
        }
    });
}

} // namespace

bool covers(const Drawing& drawing, int width, int height) {
    if (drawing.cover || drawing.blend != Blend::Normal || drawing.edge || Turn(drawing.placement.turn)) return false;
    const auto [x, y] = area(drawing, width, height);
    return !drawing.picture->transparent && drawing.placement.opacity == Rational{1} && x.first == 0 && y.first == 0 && x.last == width && y.last == height;
}

Image compose(std::span<const Drawing> drawings, int width, int height) {
    if (width <= 0 || height <= 0) throw std::invalid_argument("A canvas needs a size");
    static const Curve curve;
    const auto columns = static_cast<std::size_t>(width);
    Image canvas{width, height, {}};
    canvas.pixels.assign(columns * static_cast<std::size_t>(height), 0xff000000);
    // Drawings without a cover go row by row, all at once.
    const auto draw = [&](Image& onto, std::span<const Drawing> some) {
        if (some.empty()) return;
        std::vector<Ready> ready;
        ready.reserve(some.size());
        std::vector<Shares> shares;
        for (const auto& drawing : some) {
            ready.emplace_back(drawing, width, height);
            shares.emplace_back(drawing, width, height);
        }
        const int workers = workersFor(onto.pixels.size());
        // One row for each worker: the background of the first picture of a crossfade.
        std::vector<std::uint32_t> backgrounds(columns * static_cast<std::size_t>(workers));
        forRows(height, workers, [&](int y, int worker) {
            std::uint32_t* const row = onto.pixels.data() + static_cast<std::size_t>(y) * columns;
            std::uint32_t* const background = backgrounds.data() + static_cast<std::size_t>(worker) * columns;
            for (std::size_t i = 0; i < ready.size(); ++i) {
                if (i + 1 < ready.size() && some[i + 1].share < Rational{1}) std::copy_n(row, columns, background);
                if (i == 0 || some[i].share >= Rational{1}) {
                    ready[i].draw(curve, y, row);
                    continue;
                }
                ready[i].draw(curve, y, background);
                shares[i].mix(curve, y, row, background, columns);
            }
        });
    };
    const auto one = [&](Image& onto, const Drawing& drawing) {
        if (drawing.cover) hide(curve, onto, drawing);
        else draw(onto, {&drawing, 1});
    };
    std::size_t waiting = 0; // the first drawing that is not on the canvas yet
    for (std::size_t i = 0; i < drawings.size();) {
        const bool pair = i + 1 < drawings.size() && drawings[i + 1].share < Rational{1};
        const std::size_t next = i + (pair ? 2 : 1);
        if (drawings[i].cover || (pair && drawings[i + 1].cover)) {
            draw(canvas, drawings.subspan(waiting, i - waiting));
            if (pair) {
                Image second = canvas;
                one(canvas, drawings[i]);
                one(second, drawings[i + 1]);
                const Shares shares(drawings[i + 1], width, height);
                forRows(height, workersFor(canvas.pixels.size()), [&](int y, int) {
                    const std::size_t at = static_cast<std::size_t>(y) * columns;
                    shares.mix(curve, y, canvas.pixels.data() + at, second.pixels.data() + at, columns);
                });
            } else {
                hide(curve, canvas, drawings[i]);
            }
            waiting = next;
        }
        i = next;
    }
    draw(canvas, drawings.subspan(waiting));
    return canvas;
}

} // namespace librestory
