// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/timeline.hpp"

#include <QMouseEvent>
#include <QQuickWindow>
#include <QSGRectangleNode>
#include <QStyleHints>
#include <QGuiApplication>
#include <algorithm>
#include <cmath>

namespace librestory {
namespace {

struct Box {
    QRectF rect;
    QColor color;
};

} // namespace

Timeline::Timeline(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    setAcceptedMouseButtons(Qt::LeftButton);
    setClip(true);
    setActiveFocusOnTab(true);
}

void Timeline::setEditor(Editor* editor) {
    if (editor == editor_) return;
    if (editor_) disconnect(editor_, nullptr, this, nullptr);
    editor_ = editor;
    if (editor_) connect(editor_, &Editor::changed, this, &Timeline::refresh);
    Q_EMIT editorChanged();
    refresh();
}

void Timeline::refresh() {
    // An undo or a removal can take the selected clip away.
    bool found = false;
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr)
        for (const auto& track : sequence->tracks)
            for (const auto& clip : track->clips)
                if (clip.id == selected_) {
                    found = true;
                    selectedLink_ = clip.link;
                }
    if (!found) {
        selected_ = {};
        selectedLink_ = {};
        grabbed_.reset();
    }
    Q_EMIT tracksChanged();
    Q_EMIT viewChanged();
    update();
}

qreal Timeline::framesPerSecond() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return 25;
    return static_cast<qreal>(sequence->rate.num()) / static_cast<qreal>(sequence->rate.den());
}

QStringList Timeline::trackNames() const {
    QStringList names;
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr) {
        const auto order = lines(*sequence);
        auto video = std::count_if(order.begin(), order.end(),
                                   [&](std::size_t t) { return sequence->tracks[t]->kind == TrackKind::Video; });
        int audio = 0;
        for (const std::size_t t : order)
            names.append(sequence->tracks[t]->kind == TrackKind::Video ? QStringLiteral("V%1").arg(video--)
                                                                       : QStringLiteral("A%1").arg(++audio));
    }
    return names;
}

std::vector<std::size_t> Timeline::lines(const Sequence& sequence) {
    std::vector<std::size_t> order;
    for (std::size_t t = sequence.tracks.size(); t-- > 0;)
        if (sequence.tracks[t]->kind == TrackKind::Video) order.push_back(t);
    for (std::size_t t = 0; t < sequence.tracks.size(); ++t)
        if (sequence.tracks[t]->kind == TrackKind::Audio) order.push_back(t);
    return order;
}

std::int64_t Timeline::frameAt(qreal x) const { return static_cast<std::int64_t>(std::floor(origin_ + x / zoom_)); }

QPointF Timeline::position(std::int64_t frame, std::size_t track) const {
    const auto order = lines(*editor_->sequence());
    const auto line = std::find(order.begin(), order.end(), track) - order.begin();
    return {(static_cast<qreal>(frame) - origin_) * zoom_, (static_cast<qreal>(line) + .5) * row};
}

std::optional<Timeline::Hit> Timeline::hit(QPointF point) const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence || point.y() < 0) return std::nullopt;
    const auto line = static_cast<std::size_t>(point.y() / row);
    if (line >= sequence->tracks.size()) return std::nullopt;
    const std::size_t track = lines(*sequence)[line];
    for (const auto& clip : sequence->tracks[track]->clips)
        if (clip.frames.contains(frameAt(point.x()))) return Hit{track, clip};
    return std::nullopt;
}

void Timeline::setPlayhead(std::int64_t frame) {
    playhead_ = std::max<std::int64_t>(0, frame);
    Q_EMIT viewChanged();
    update();
}

void Timeline::setView(qreal origin, qreal zoom) {
    zoom_ = std::clamp(zoom, .02, 40.);
    origin_ = std::max(0., origin);
    Q_EMIT viewChanged();
    update();
}

void Timeline::step(qint64 frames) { goTo(playhead_ + frames); }

void Timeline::goTo(qint64 frame) {
    setPlayhead(frame);
    const qreal x = (static_cast<qreal>(playhead_) - origin_) * zoom_;
    if (x < 0 || x > width()) setView(static_cast<qreal>(playhead_) - width() / zoom_ / 2, zoom_);
}

void Timeline::splitAtPlayhead() {
    if (editor_ && selected_) editor_->apply(SplitClip{selected_, playhead_});
}

void Timeline::removeSelected() {
    if (editor_ && selected_) editor_->apply(RemoveClip{selected_});
}

void Timeline::mousePressEvent(QMouseEvent* event) {
    forceActiveFocus(Qt::MouseFocusReason);
    const auto target = hit(event->position());
    selected_ = target ? target->clip.id : ClipId{};
    selectedLink_ = target ? target->clip.link : LinkId{};
    drag_ = 0;
    grabbed_.reset();
    if (target) grabbed_ = event->position().x();
    setPlayhead(frameAt(event->position().x()));
}

void Timeline::mouseMoveEvent(QMouseEvent* event) {
    const qreal x = event->position().x();
    if (!grabbed_) {
        setPlayhead(frameAt(x));
        return;
    }
    // A click that shakes a little is not a move.
    const qreal distance = x - *grabbed_;
    if (drag_ == 0 && std::abs(distance) < QGuiApplication::styleHints()->startDragDistance()) return;
    drag_ = std::llround(distance / zoom_);
    update();
}

void Timeline::mouseReleaseEvent(QMouseEvent*) {
    const std::int64_t delta = std::exchange(drag_, 0);
    const bool moved = grabbed_ && delta;
    grabbed_.reset();
    // One drag is one edit, so one undo takes it back.
    if (moved && editor_) editor_->apply(MoveClip{selected_, delta});
    update();
}

void Timeline::mouseUngrabEvent() {
    grabbed_.reset();
    drag_ = 0;
    update();
}

void Timeline::wheelEvent(QWheelEvent* event) {
    const qreal steps = (event->angleDelta().y() + event->angleDelta().x()) / 120.;
    if (event->modifiers() & Qt::ControlModifier) {
        // The frame under the pointer stays in place.
        const qreal x = event->position().x();
        const qreal anchor = origin_ + x / zoom_;
        const qreal zoom = std::clamp(zoom_ * std::pow(1.2, steps), .02, 40.);
        setView(anchor - x / zoom, zoom);
    } else {
        setView(origin_ - steps * 60 / zoom_, zoom_);
    }
}

void Timeline::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    update();
}

QSGNode* Timeline::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    std::vector<Box> boxes;
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    const auto order = sequence ? lines(*sequence) : std::vector<std::size_t>{};
    // A moved group may enter the view from outside, so look further by the drag distance.
    const std::int64_t reach = std::abs(drag_);
    const std::int64_t first = frameAt(0) - reach, last = frameAt(width()) + 1 + reach;
    for (std::size_t line = 0; line < order.size(); ++line) {
        const Track& track = *sequence->tracks[order[line]];
        const qreal top = static_cast<qreal>(line) * row;
        boxes.push_back({{0, top + 1, width(), row - 2}, QColor(0x20, 0x26, 0x2e)});
        const auto& clips = track.clips;
        qreal drawn = -2;
        auto clip = std::partition_point(clips.begin(), clips.end(),
                                         [&](const Clip& c) { return c.frames.end <= first; });
        for (; clip != clips.end() && clip->frames.start < last; ++clip) {
            const bool chosen = clip->id == selected_ || (selectedLink_ && clip->link == selectedLink_);
            const auto shift = static_cast<qreal>(chosen ? drag_ : 0);
            const qreal left = std::max(-2., (static_cast<qreal>(clip->frames.start) + shift - origin_) * zoom_);
            const qreal right = std::min(width() + 2, (static_cast<qreal>(clip->frames.end) + shift - origin_) * zoom_);
            // Clips that end inside the last drawn pixel add nothing. This bounds the
            // number of rectangles by the width of the view.
            if (right <= left || (!chosen && right < drawn + 1)) continue;
            drawn = std::max(drawn, right);
            const QRectF frame(left, top + 3, std::max(1., right - left - (right - left > 4 ? 1 : 0)), row - 6);
            const QColor color = track.kind == TrackKind::Video ? QColor(0x30, 0x59, 0x81) : QColor(0x19, 0x66, 0x5f);
            boxes.push_back({frame, chosen ? QColor(0xff, 0xb3, 0x63) : color});
            if (chosen && frame.width() > 5) boxes.push_back({frame.adjusted(2, 2, -2, -2), color});
        }
    }
    const qreal x = (static_cast<qreal>(playhead_) - origin_) * zoom_;
    if (!order.empty()) boxes.push_back({{x, 0, 2, static_cast<qreal>(order.size()) * row}, QColor(0xf1, 0xf4, 0xf7)});

    // Plain rectangles, because the software renderer ignores custom geometry.
    // That renderer also loses the position of children under a plain QSGNode.
    QSGNode* node = old ? old : new QSGTransformNode;
    QSGNode* next = node->firstChild();
    for (const auto& [rect, color] : boxes) {
        auto* rectangle = static_cast<QSGRectangleNode*>(next);
        if (rectangle) {
            next = next->nextSibling();
        } else {
            rectangle = window()->createRectangleNode();
            node->appendChildNode(rectangle);
        }
        rectangle->setRect(rect);
        rectangle->setColor(color);
    }
    while (next) {
        QSGNode* unused = next;
        next = next->nextSibling();
        node->removeChildNode(unused);
        delete unused;
    }
    return node;
}

} // namespace librestory
