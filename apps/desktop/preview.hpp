// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QQuickItem>
#include <condition_variable>
#include <mutex>

#include "apps/desktop/editor.hpp"
#include "apps/desktop/renderer.hpp"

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

public:
    explicit Preview(QQuickItem* parent = nullptr);
    ~Preview() override;

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    qint64 frame() const { return frame_; }
    void setFrame(qint64);
    // While playing, the pictures after the playhead are prepared.
    bool playing() const { return playing_; }
    void setPlaying(bool);
    // Why there is no picture, or nothing.
    QString message() const { return message_; }
    // Frame that the current picture or message belongs to, -1 before the first.
    qint64 shownFrame() const { return shownFrame_; }
    // True when the newest request is on screen.
    bool settled() const { return wanted_ == published_; }

Q_SIGNALS:
    void editorChanged();
    void frameChanged();
    void playingChanged();
    void shown();

protected:
    void geometryChange(const QRectF&, const QRectF&) override;
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;

private:
    static constexpr std::int64_t lookahead = 8; // frames
    static constexpr std::int64_t preparation = 60; // frames, because opening a long file takes a while
    struct Job {
        std::uint64_t number = 0;
        std::int64_t frame = 0;
        Renderer::Targets layers;
        std::vector<Renderer::Targets> next;
        std::vector<Renderer::Target> soon; // clips that a crossfade brings in
        QSize size;
        std::stop_token stop;
    };
    void request();
    void publish(std::uint64_t number, std::int64_t frame, QImage, const QString& message);
    void work(std::stop_token);
    bool superseded();

    Editor* editor_ = nullptr;
    qint64 frame_ = 0;
    qint64 shownFrame_ = -1;
    bool playing_ = false;
    std::uint64_t project_ = 0;
    std::uint64_t wanted_ = 0;
    std::uint64_t published_ = 0;
    QString message_;
    QImage image_;
    bool newImage_ = false;
    std::stop_source reading_; // stops when another project opens

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<Job> waiting_;
    bool release_ = false; // close all files, so that the folder of a closed project can move
    Renderer renderer_; // worker only
    std::jthread worker_;       // last, so that it starts after the rest
};

} // namespace librestory
