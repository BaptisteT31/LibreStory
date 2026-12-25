// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/histogram.hpp"

#include <QPainter>
#include <algorithm>
#include <cmath>

namespace librestory {

Distribution distribution(const QImage& picture) {
    Distribution result;
    if (picture.isNull()) return result;
    const QImage image = picture.format() == QImage::Format_RGB32 ? picture : picture.convertToFormat(QImage::Format_RGB32);
    constexpr double enough = 200'000;
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(image.width()) * image.height() / enough)));
    int all = 0, black = 0, white = 0;
    for (int y = step / 2; y < image.height(); y += step) {
        const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = step / 2; x < image.width(); x += step) {
            const std::array values{qRed(line[x]), qGreen(line[x]), qBlue(line[x])};
            for (std::size_t c = 0; c < 3; ++c) ++result.counts[c][static_cast<std::size_t>(values[c])];
            const auto [least, most] = std::ranges::minmax(values);
            black += most <= 2;
            white += least >= 253;
            ++all;
        }
    }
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

void Histogram::count() {
    if (!isVisible()) return;
    now_ = distribution(source_ ? source_->image() : QImage());
    Q_EMIT counted();
    update();
}

void Histogram::paint(QPainter* painter) {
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
