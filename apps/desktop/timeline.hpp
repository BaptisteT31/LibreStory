// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QQuickItem>

#include "apps/desktop/editor.hpp"

namespace librestory {

// Draws and edits the clips of the open project. Only visible clips cost time.
class Timeline : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(qreal origin READ origin NOTIFY viewChanged)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY viewChanged)
    Q_PROPERTY(qreal rowHeight READ rowHeight CONSTANT)
    Q_PROPERTY(qint64 playhead READ playhead NOTIFY viewChanged)
    Q_PROPERTY(qreal seconds READ seconds NOTIFY viewChanged)
    Q_PROPERTY(qreal framesPerSecond READ framesPerSecond NOTIFY viewChanged)
    Q_PROPERTY(QStringList trackNames READ trackNames NOTIFY tracksChanged)

public:
    explicit Timeline(QQuickItem* parent = nullptr);

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    qreal origin() const { return origin_; }
    qreal zoom() const { return zoom_; }
    qreal rowHeight() const { return row; }
    qint64 playhead() const { return playhead_; }
    qreal framesPerSecond() const;
    qreal seconds() const { return static_cast<qreal>(playhead_) / framesPerSecond(); }
    QStringList trackNames() const;
    ClipId selected() const { return selected_; }
    QPointF position(std::int64_t frame, std::size_t track) const;

    Q_INVOKABLE void splitAtPlayhead();
    Q_INVOKABLE void removeSelected();
    Q_INVOKABLE void step(qint64 frames);
    Q_INVOKABLE void goTo(qint64 frame);

Q_SIGNALS:
    void editorChanged();
    void viewChanged();
    void tracksChanged();

protected:
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseUngrabEvent() override;
    void wheelEvent(QWheelEvent*) override;
    void geometryChange(const QRectF&, const QRectF&) override;
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;

private:
    static constexpr qreal row = 44;
    struct Hit {
        std::size_t track;
        Clip clip;
    };
    // Track index of each line: pictures with the topmost layer first, then sound.
    static std::vector<std::size_t> lines(const Sequence&);
    std::int64_t frameAt(qreal x) const;
    std::optional<Hit> hit(QPointF) const;
    void setPlayhead(std::int64_t);
    void setView(qreal origin, qreal zoom);
    void refresh();

    Editor* editor_ = nullptr;
    qreal origin_ = 0; // first visible frame
    qreal zoom_ = 1;   // pixels per frame
    std::int64_t playhead_ = 0;
    ClipId selected_;
    LinkId selectedLink_;
    std::optional<qreal> grabbed_; // x where the drag of the selected clip began
    std::int64_t drag_ = 0;
};

} // namespace librestory
