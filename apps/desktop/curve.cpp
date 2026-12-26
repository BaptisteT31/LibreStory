// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/curve.hpp"

#include <QPainter>
#include <algorithm>
#include <cmath>

#include "engine/video/grade.hpp"

namespace librestory {
namespace {

constexpr double least = .01; // between two points

} // namespace

CurvePoint curvePoint(QPointF point) {
    const auto exact = [](double value) { return Rational(std::llround(std::clamp(value, 0., 1.) * 1000), 1000); };
    return {exact(point.x()), exact(point.y())};
}

QPointF curvePoint(const CurvePoint& point) {
    const auto real = [](const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); };
    return {real(point.from), real(point.to)};
}

CurveEditor::CurveEditor(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAcceptedMouseButtons(Qt::LeftButton);
    setActiveFocusOnTab(true);
    setAntialiasing(true);
    steps_.setSingleShot(true);
    steps_.setInterval(50);
    connect(&steps_, &QTimer::timeout, this, &CurveEditor::tell);
    connect(this, &CurveEditor::inkChanged, this, [this] { update(); });
    connect(this, &QQuickItem::enabledChanged, this, [this] { update(); });
}

QVariantList CurveEditor::points() const {
    QVariantList list;
    for (const QPointF& point : line_) list.push_back(point);
    return list;
}

void CurveEditor::setPoints(const QVariantList& list) {
    if (dragging_) return;
    std::vector<QPointF> wanted;
    for (const QVariant& point : list) wanted.push_back(point.toPointF());
    if (wanted.size() < 2) wanted = {{0, 0}, {1, 1}};
    if (wanted == line_) return;
    // The chosen one stays chosen if it is still there.
    const auto same = chosen_ < 0 ? wanted.end() : std::ranges::find(wanted, at());
    chosen_ = same == wanted.end() ? -1 : static_cast<int>(same - wanted.begin());
    line_ = std::move(wanted);
    show();
}

void CurveEditor::show() {
    Q_EMIT pointsChanged();
    update();
}

void CurveEditor::tell() {
    steps_.stop();
    Q_EMIT moved(points(), first_);
    first_ = false;
}

QRectF CurveEditor::area() const { return boundingRect().adjusted(6, 6, -6, -6); }
QPointF CurveEditor::spot(QPointF point) const { return {area().left() + point.x() * area().width(), area().bottom() - point.y() * area().height()}; }
QPointF CurveEditor::value(QPointF spot) const { return {(spot.x() - area().left()) / area().width(), (area().bottom() - spot.y()) / area().height()}; }

int CurveEditor::near(QPointF where) const {
    int best = -1;
    double distance = 12;
    for (int i = 0; i < count(); ++i) {
        const QPointF off = spot(line_[static_cast<std::size_t>(i)]) - where;
        if (const double found = std::hypot(off.x(), off.y()); found < distance) {
            distance = found;
            best = i;
        }
    }
    return best;
}

bool CurveEditor::add(QPointF point) {
    if (line_.size() >= mostCurvePoints) return false;
    const auto next = std::ranges::find_if(line_, [&](const QPointF& p) { return p.x() > point.x(); });
    // At an end, there is no room beside the first or the last point.
    if (next == line_.begin() || next == line_.end() || point.x() - (next - 1)->x() < least || next->x() - point.x() < least) return false;
    chosen_ = static_cast<int>(next - line_.begin());
    line_.insert(next, {point.x(), std::clamp(point.y(), 0., 1.)});
    return true;
}

void CurveEditor::move(QPointF to) {
    const auto i = static_cast<std::size_t>(chosen_);
    const double low = i ? line_[i - 1].x() + least : 0, high = i + 1 < line_.size() ? line_[i + 1].x() - least : 1;
    line_[i] = curvePoint(curvePoint(QPointF(std::clamp(to.x(), low, std::max(low, high)), to.y())));
    show();
}

void CurveEditor::remove() {
    if (chosen_ <= 0 || chosen_ + 1 >= count()) return;
    line_.erase(line_.begin() + chosen_);
    --chosen_;
    first_ = true;
    show();
    tell();
}

void CurveEditor::mousePressEvent(QMouseEvent* event) {
    forceActiveFocus(Qt::MouseFocusReason);
    setKeepMouseGrab(true); // the panel around it would scroll instead
    const QPointF where = event->position();
    first_ = true;
    if (const int taken = near(where); taken >= 0) {
        chosen_ = taken;
        hold_ = spot(at()) - where;
        dragging_ = true;
        show();
        return;
    }
    if (!add(value(where))) return;
    hold_ = {};
    dragging_ = true;
    move(value(where));
    tell();
}

void CurveEditor::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_ || chosen_ < 0) return; // none if it lost the focus
    const QPointF before = at();
    move(value(event->position() + hold_));
    if (at() != before && !steps_.isActive()) steps_.start();
}

void CurveEditor::mouseReleaseEvent(QMouseEvent*) {
    if (steps_.isActive()) tell();
    dragging_ = false;
}

void CurveEditor::mouseUngrabEvent() {
    if (steps_.isActive()) tell();
    dragging_ = false;
}

void CurveEditor::mouseDoubleClickEvent(QMouseEvent* event) {
    // The first of the two clicks may have added this point.
    dragging_ = false;
    steps_.stop();
    chosen_ = near(event->position());
    remove();
}

void CurveEditor::keyPressEvent(QKeyEvent* event) {
    const double step = event->modifiers() & Qt::ShiftModifier ? .1 : .01;
    const bool ours = !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier));
    const auto by = [&](double x, double y) {
        if (chosen_ < 0) chosen_ = 0;
        const QPointF before = at();
        move(before + QPointF(x, y));
        first_ = true;
        if (at() != before) tell();
    };
    const auto choose = [&](int other) {
        chosen_ = std::clamp(other, 0, count() - 1);
        show();
    };
    if (!ours) return event->ignore();
    switch (event->key()) {
    case Qt::Key_Left: return by(-step, 0);
    case Qt::Key_Right: return by(step, 0);
    case Qt::Key_Up: return by(0, step);
    case Qt::Key_Down: return by(0, -step);
    case Qt::Key_PageUp: return choose(chosen_ - 1);
    case Qt::Key_PageDown: return choose(chosen_ + 1);
    case Qt::Key_Delete: // never the clip
    case Qt::Key_Backspace: return remove();
    case Qt::Key_Insert: {
        const auto left = static_cast<std::size_t>(std::clamp(chosen_, 0, count() - 2));
        const double middle = (line_[left].x() + line_[left + 1].x()) / 2;
        if (!add({middle, curved(stored(), {middle})[0]})) return;
        first_ = true;
        move(at());
        return tell();
    }
    default: event->ignore();
    }
}

void CurveEditor::focusInEvent(QFocusEvent* event) {
    QQuickPaintedItem::focusInEvent(event);
    if (chosen_ < 0) chosen_ = 0;
    show();
}

void CurveEditor::focusOutEvent(QFocusEvent* event) {
    QQuickPaintedItem::focusOutEvent(event);
    chosen_ = -1;
    show();
}

std::vector<CurvePoint> CurveEditor::stored() const {
    std::vector<CurvePoint> points;
    for (const QPointF& point : line_) points.push_back(curvePoint(point));
    return points;
}

void CurveEditor::paint(QPainter* painter) {
    const QRectF inside = area();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setOpacity(isEnabled() ? 1 : .4);
    painter->fillRect(boundingRect(), QColor(0x20, 0x26, 0x2e));
    painter->setPen(QColor(255, 255, 255, 28));
    for (int i = 0; i <= 4; ++i) {
        painter->drawLine(QPointF(inside.left() + inside.width() * i / 4, inside.top()), QPointF(inside.left() + inside.width() * i / 4, inside.bottom()));
        painter->drawLine(QPointF(inside.left(), inside.top() + inside.height() * i / 4), QPointF(inside.right(), inside.top() + inside.height() * i / 4));
    }
    painter->drawLine(inside.bottomLeft(), inside.topRight()); // changes nothing
    std::vector<double> places;
    const int steps = std::max(2, static_cast<int>(inside.width()));
    for (int i = 0; i <= steps; ++i) places.push_back(static_cast<double>(i) / steps);
    const std::vector<double> values = curved(stored(), places);
    QPolygonF curve;
    for (std::size_t i = 0; i < places.size(); ++i) curve << spot({places[i], values[i]});
    painter->setPen(QPen(ink_, 1.6));
    painter->drawPolyline(curve);
    for (int i = 0; i < count(); ++i) {
        const bool now = i == chosen_;
        painter->setPen(QPen(now ? QColor(0x65, 0xc7, 0xff) : ink_, now ? 2 : 1.4));
        painter->setBrush(now ? QColor(Qt::white) : QColor(0x20, 0x26, 0x2e));
        painter->drawEllipse(spot(line_[static_cast<std::size_t>(i)]), 4.5, 4.5);
    }
    if (hasActiveFocus()) {
        painter->setPen(QColor(0x65, 0xc7, 0xff));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(boundingRect().adjusted(.5, .5, -.5, -.5));
    }
}

} // namespace librestory
