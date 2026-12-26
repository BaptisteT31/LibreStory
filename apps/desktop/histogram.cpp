// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/histogram.hpp"

#include <QPainter>
#include <QQuickWindow>
#include <algorithm>
#include <cmath>
#include <vector>

namespace librestory {

namespace {

// Calls use(x, color) for pixels that are evenly spread over the picture.
template <class Use>
void sample(const QImage& picture, const Use& use) {
    const QImage image = picture.format() == QImage::Format_RGB32 ? picture : picture.convertToFormat(QImage::Format_RGB32);
    constexpr double enough = 200'000;
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(image.width()) * image.height() / enough)));
    for (int y = step / 2; y < image.height(); y += step) {
        const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = step / 2; x < image.width(); x += step) use(x, line[x]);
    }
}

double luma(QRgb color) { return .2126 * qRed(color) + .7152 * qGreen(color) + .0722 * qBlue(color); }

using Square = std::vector<int>; // counts, row by row

// Rare values can still be seen next to frequent ones.
template <class Color>
QImage drawing(const Square& counts, QSize size, const Color& color) {
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const int highest = *std::ranges::max_element(counts);
    for (int y = 0; y < size.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < size.width(); ++x)
            if (const int count = counts[static_cast<std::size_t>(y) * static_cast<std::size_t>(size.width()) + static_cast<std::size_t>(x)])
                line[x] = qPremultiply((color(x, y) & 0xffffffu) | static_cast<QRgb>(120 + std::lround(135 * std::sqrt(static_cast<double>(count) / highest))) << 24);
    }
    return out;
}

} // namespace

QImage waveform(const QImage& picture, QSize size) {
    if (picture.isNull() || size.isEmpty()) return {};
    const auto wide = static_cast<std::size_t>(size.width());
    Square counts(wide * static_cast<std::size_t>(size.height()));
    sample(picture, [&](int x, QRgb color) {
        const auto column = static_cast<std::size_t>(std::int64_t{x} * size.width() / picture.width());
        ++counts[static_cast<std::size_t>(std::lround((255 - luma(color)) * (size.height() - 1) / 255)) * wide + column];
    });
    return drawing(counts, size, [](int, int) { return qRgb(190, 215, 205); });
}

QPointF hue(QRgb color) {
    const double gray = luma(color);
    return {128 + (qBlue(color) - gray) / 1.8556, 128 - (qRed(color) - gray) / 1.5748};
}

QImage vectorscope(const QImage& picture, int side) {
    if (picture.isNull() || side <= 0) return {};
    const auto wide = static_cast<std::size_t>(side);
    Square counts(wide * wide);
    sample(picture, [&](int, QRgb color) {
        const QPointF at = hue(color);
        const auto place = [&](double value) { return static_cast<std::size_t>(std::clamp(static_cast<int>(value * side / 256), 0, side - 1)); };
        ++counts[place(at.y()) * wide + place(at.x())];
    });
    return drawing(counts, {side, side}, [side](int x, int y) { // each point in its own color, bright enough to be seen
        const double blue = (x * 256. / side - 128) * 1.8556, red = (128 - y * 256. / side) * 1.5748, green = -(.2126 * red + .0722 * blue) / .7152, lift = 255 - std::max({red, green, blue});
        const auto part = [&](double value) { return static_cast<int>(std::clamp(value + lift, 0., 255.)); };
        return qRgb(part(red), part(green), part(blue));
    });
}

Distribution distribution(const QImage& picture) {
    Distribution result;
    if (picture.isNull()) return result;
    int all = 0, black = 0, white = 0;
    sample(picture, [&](int, QRgb color) {
        const std::array values{qRed(color), qGreen(color), qBlue(color)};
        for (std::size_t c = 0; c < 3; ++c) ++result.counts[c][static_cast<std::size_t>(values[c])];
        const auto [least, most] = std::ranges::minmax(values);
        black += most <= 2;
        white += least >= 253;
        ++all;
    });
    result.black = 100. * black / all;
    result.white = 100. * white / all;
    return result;
}

Histogram::Histogram(QQuickItem* parent) : QQuickPaintedItem(parent) {
    connect(this, &QQuickItem::visibleChanged, this, &Histogram::count);
}

void Histogram::setSource(Preview* source) {
    if (source == source_) return;
    if (source_) disconnect(source_, nullptr, this, nullptr);
    source_ = source;
    if (source_) connect(source_, &Preview::shown, this, &Histogram::count);
    Q_EMIT sourceChanged();
    count();
}

void Histogram::setView(int view) {
    if (view == view_ || view < 0 || view > 2) return;
    view_ = view;
    Q_EMIT viewChanged();
    count();
}

void Histogram::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickPaintedItem::geometryChange(now, before);
    if (view_ != 0 && now.size() != before.size()) count();
}

void Histogram::count() {
    if (!isVisible()) return;
    const QImage picture = source_ ? source_->image() : QImage();
    now_ = distribution(picture);
    // As large as on the screen: made smaller later, thin lines would nearly vanish.
    const double dots = window() ? window()->effectiveDevicePixelRatio() : 1;
    const QSize size = (boundingRect().size() * dots).toSize();
    drawn_ = view_ == 1 ? waveform(picture, size) : view_ == 2 ? vectorscope(picture, std::min(size.width(), size.height())) : QImage();
    Q_EMIT counted();
    update();
}

void Histogram::paint(QPainter* painter) {
    if (view_ == 1) {
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        painter->drawImage(boundingRect(), drawn_);
        painter->setPen(QColor(255, 255, 255, 40)); // black, white and the quarters between them
        for (int i = 0; i <= 4; ++i) painter->drawLine(QPointF(0, .5 + (height() - 1) * i / 4), QPointF(width(), .5 + (height() - 1) * i / 4));
        return;
    }
    if (view_ == 2) {
        painter->setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        const double most = std::min(width(), height());
        painter->translate((width() - most) / 2, (height() - most) / 2);
        painter->scale(most / 256, most / 256);
        QPen thin(QColor(255, 255, 255, 70));
        thin.setCosmetic(true);
        painter->setPen(thin);
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(QPointF(128, 128), 127, 127);
        painter->drawLine(QPointF(128, 124), QPointF(128, 132));
        painter->drawLine(QPointF(124, 128), QPointF(132, 128));
        const QPointF skin = hue(qRgb(224, 172, 144)) - QPointF(128, 128); // of every shade, light or dark
        painter->drawLine(QPointF(128, 128), QPointF(128, 128) + skin * (120 / std::hypot(skin.x(), skin.y())));
        painter->drawImage(QRectF(0, 0, 256, 256), drawn_);
        for (const QRgb pure : {qRgb(191, 0, 0), qRgb(191, 191, 0), qRgb(0, 191, 0), qRgb(0, 191, 191), qRgb(0, 0, 191), qRgb(191, 0, 191)}) {
            thin.setColor(QColor(pure).lighter(130));
            painter->setPen(thin);
            painter->drawRect(QRectF(hue(pure) - QPointF(6, 6), QSizeF(12, 12)));
        }
        return;
    }
    // Black bars and burnt skies are often the most frequent values by far. They are cut
    // off, so that everything between them can be seen.
    int highest = 0;
    for (const auto& counts : now_.counts) highest = std::max(highest, *std::max_element(counts.begin() + 3, counts.end() - 3));
    if (highest == 0)
        for (const auto& counts : now_.counts) highest = std::max(highest, *std::ranges::max_element(counts));
    if (highest == 0) return;
    painter->setCompositionMode(QPainter::CompositionMode_Plus);
    constexpr std::array colors{QColor(190, 40, 40), QColor(40, 160, 40), QColor(50, 70, 210)};
    const double wide = width() / 256;
    for (std::size_t c = 0; c < 3; ++c)
        for (std::size_t value = 0; value < 256; ++value) {
            const double tall = height() * std::min(1., static_cast<double>(now_.counts[c][value]) / highest);
            painter->fillRect(QRectF(static_cast<double>(value) * wide, height() - tall, wide, tall), colors[c]);
        }
}

} // namespace librestory
