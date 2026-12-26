// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QColor>
#include <QQuickPaintedItem>
#include <QTimer>
#include <QVariantList>

#include "core/edit/model.hpp"

namespace librestory {

// A curve that is changed with the mouse or the keyboard. Dark is at the left and at the
// bottom. A press adds a point or takes the one that is near, a double click removes it.
// The first and the last point always stay.
// Keys: arrows move the chosen point by 1 %, with Shift by 10, Page Up and Page Down choose
// another one, Insert adds one after it and Delete removes it.
class CurveEditor : public QQuickPaintedItem {
    Q_OBJECT
    // QPointF from 0 to 1, x is before and y after. Empty for a straight line.
    Q_PROPERTY(QVariantList points READ points WRITE setPoints NOTIFY pointsChanged)
    Q_PROPERTY(QColor ink MEMBER ink_ NOTIFY inkChanged)
    Q_PROPERTY(int chosen READ chosen NOTIFY pointsChanged) // -1 for none
    Q_PROPERTY(int count READ count NOTIFY pointsChanged)
    Q_PROPERTY(QPointF at READ at NOTIFY pointsChanged) // of the chosen point

public:
    explicit CurveEditor(QQuickItem* parent = nullptr);
    QVariantList points() const;
    // Ignored during a drag, which already shows what it asks for.
    void setPoints(const QVariantList&);
    int chosen() const { return chosen_; }
    int count() const { return static_cast<int>(line_.size()); }
    QPointF at() const { return chosen_ < 0 ? QPointF() : line_[static_cast<std::size_t>(chosen_)]; }
    void paint(QPainter*) override;

Q_SIGNALS:
    void pointsChanged();
    void inkChanged();
    // Wanted by the person. All steps after a first one belong to the same edit.
    void moved(const QVariantList& points, bool first);

protected:
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mouseUngrabEvent() override;
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;

private:
    QRectF area() const; // without the edge, so that points at the ends can be seen
    QPointF spot(QPointF point) const;
    QPointF value(QPointF spot) const;
    int near(QPointF spot) const;
    bool add(QPointF point); // and chooses it
    void move(QPointF to);   // the chosen one, between its neighbors
    void remove();
    void tell();
    void show();
    std::vector<CurvePoint> stored() const;

    std::vector<QPointF> line_{{0, 0}, {1, 1}};
    int chosen_ = -1;
    bool dragging_ = false, first_ = true;
    QPointF hold_; // from the mouse to the point that it took
    QTimer steps_; // not an edit for each pixel
    QColor ink_ = Qt::white;
};

// Between the points of a curve, see CurvePoint.
CurvePoint curvePoint(QPointF);
QPointF curvePoint(const CurvePoint&);

} // namespace librestory
