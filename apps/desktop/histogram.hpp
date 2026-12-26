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

// How bright the picture is from left to right, on a drawing of this size: a point is where
// the picture has it, and at the top if it is white. The more often a value is there, the lighter.
QImage waveform(const QImage&, QSize);
// Which colors the picture has, on a square. Gray is in the middle, and a color is
// farther away the stronger it is: red at the top, blue at the right (BT.709).
QImage vectorscope(const QImage&, int side);
// The place of a color there, if the side is 256.
QPointF hue(QRgb);

// Draws one of three things about what the preview shows. View 0 is the distribution, dark
// values at the left and gray where all three colors are, 1 the waveform and 2 the
// vectorscope, with marks for the six pure colors at 75 % and a line for skin.
// Counts nothing while it is hidden.
class Histogram : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Preview* source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int view READ view WRITE setView NOTIFY viewChanged)
    Q_PROPERTY(double black READ black NOTIFY counted)
    Q_PROPERTY(double white READ white NOTIFY counted)

public:
    explicit Histogram(QQuickItem* parent = nullptr);
    Preview* source() const { return source_; }
    void setSource(Preview*);
    int view() const { return view_; }
    void setView(int);
    double black() const { return now_.black; }
    double white() const { return now_.white; }
    void paint(QPainter*) override;

Q_SIGNALS:
    void sourceChanged();
    void viewChanged();
    void counted();

protected:
    void geometryChange(const QRectF&, const QRectF&) override;

private:
    void count();

    QPointer<Preview> source_;
    Distribution now_;
    int view_ = 0;
    QImage drawn_; // of the views 1 and 2
};

} // namespace librestory
