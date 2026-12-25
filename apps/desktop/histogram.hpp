// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <array>

#include "apps/desktop/preview.hpp"

namespace librestory {

// How many pixels of a picture have each value of red, green and blue.
struct Distribution {
    std::array<std::array<int, 256>, 3> counts{};
    // Percent of the pixels that are nearly black or white, where details are lost.
    double black = 0, white = 0;
};
// Counts a part of the pixels of a large picture, evenly spread, in about a millisecond.
Distribution distribution(const QImage&);

// Draws the distribution of what the preview shows, dark values at the left. Where all
// three colors are, it is gray. Counts nothing while it is hidden.
class Histogram : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Preview* source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(double black READ black NOTIFY counted)
    Q_PROPERTY(double white READ white NOTIFY counted)

public:
    explicit Histogram(QQuickItem* parent = nullptr);
    Preview* source() const { return source_; }
    void setSource(Preview*);
    double black() const { return now_.black; }
    double white() const { return now_.white; }
    void paint(QPainter*) override;

Q_SIGNALS:
    void sourceChanged();
    void counted();

private:
    void count();

    QPointer<Preview> source_;
    Distribution now_;
};

} // namespace librestory
