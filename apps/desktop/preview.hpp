// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QQuickItem>
#include <condition_variable>
#include <mutex>

#include "apps/desktop/editor.hpp"
#include "apps/desktop/renderer.hpp"
#include "apps/desktop/timeline.hpp"

namespace librestory {

// Shows the picture under the playhead, with every video track. A worker decodes
// and composes, and only the newest waiting request is kept, so scrubbing never
// builds a queue.
class Preview : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(qint64 frame READ frame WRITE setFrame NOTIFY frameChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(QString message READ message NOTIFY shown)
    // Whose selected clip can be placed with the mouse.
    Q_PROPERTY(librestory::Timeline* timeline READ timeline WRITE setTimeline NOTIFY timelineChanged)
    // The canvas in this item, and the size that the whole picture of the selected
    // clip has on it at scale 1. Empty if that clip is not on screen, and the
    // whole canvas for a cover.
    Q_PROPERTY(QRectF canvas READ canvas NOTIFY outlineChanged)
    Q_PROPERTY(QSizeF fitted READ fitted NOTIFY outlineChanged)

public:
    explicit Preview(QQuickItem* parent = nullptr);
    ~Preview() override;

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    qint64 frame() const { return frame_; }
    void setFrame(qint64);
    // While playing, the pictures after the playhead are prepared.
    bool playing() const { return playing_; }
    Timeline* timeline() const { return timeline_; }
    void setTimeline(Timeline*);
    QRectF canvas() const;
    QSizeF fitted() const;
    // Centres the part of the selected picture that is left after its crop, and makes
    // it as large as possible inside the canvas, or large enough to leave no gap.
    Q_INVOKABLE void fit(bool fill);
    // Crops the selected picture to a square.
    Q_INVOKABLE void square();
    void setPlaying(bool);
    // Why there is no picture, or nothing.
    QString message() const { return message_; }
    // Frame that the current picture or message belongs to, -1 before the first.
    qint64 shownFrame() const { return shownFrame_; }
    // True when the newest request is on screen.
    bool settled() const { return wanted_ == published_; }
    // What is on screen, on the whole canvas. Null without a picture.
    const QImage& image() const { return image_; }
    // How many finished pictures wait for their frame.
    std::size_t prepared();

Q_SIGNALS:
    void editorChanged();
    void frameChanged();
    void playingChanged();
    void timelineChanged();
    void outlineChanged();
    void shown();

protected:
    void geometryChange(const QRectF&, const QRectF&) override;
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;

private:
    static constexpr std::int64_t lookahead = 8; // frames
    static constexpr std::int64_t preparation = 60; // frames, because opening a long file takes a while
    using Sizes = std::vector<std::pair<ClipId, QSize>>; // of the pictures on screen
    struct Moment {
        std::int64_t frame = 0;
        Renderer::Targets layers;
    };
    struct Job {
        std::uint64_t number = 0;
        Moment now;
        std::vector<Moment> next;
        std::vector<Renderer::Target> soon; // clips that a crossfade brings in
        QSize size;
        std::stop_token stop;
        std::shared_ptr<const Sequence> sequence;
        bool done = false; // the picture of `now` is on screen
    };
    // A finished picture that waits for its frame, so that a slow one after it does
    // not hold it up.
    struct Ready {
        std::shared_ptr<const Sequence> sequence;
        std::int64_t frame = 0;
        QSize size;
        QImage image;
        Sizes sizes;
    };
    void request();
    void publish(std::uint64_t number, std::int64_t frame, QImage, const QString& message, Sizes sizes);
    void work(std::stop_token);
    bool superseded();
    using Finished = std::tuple<QImage, QString, Sizes>; // the text says why something is missing
    // Decodes and composes.
    Finished finish(const Moment&, const Job&);
    // The same from `ready_`, or nothing.
    Finished stored(const Moment&, const Job&);

    Editor* editor_ = nullptr;
    qint64 frame_ = 0;
    qint64 shownFrame_ = -1;
    bool playing_ = false;
    std::uint64_t project_ = 0;
    std::uint64_t wanted_ = 0;
    std::uint64_t published_ = 0;
    QString message_;
    QImage image_;
    Sizes sizes_;
    Timeline* timeline_ = nullptr;
    bool newImage_ = false;
    std::stop_source reading_; // stops when another project opens

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<Job> waiting_;
    std::vector<Ready> ready_;
    bool release_ = false; // close all files, so that the folder of a closed project can move
    Renderer renderer_; // worker only
    std::jthread worker_;       // last, so that it starts after the rest
};

} // namespace librestory
