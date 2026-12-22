// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QQuickItem>
#include <condition_variable>
#include <list>
#include <mutex>

#include "apps/desktop/editor.hpp"

namespace librestory {

// Shows the picture under the playhead. A worker decodes, and only the newest
// waiting request is kept, so scrubbing never builds a queue.
// ponytail: shows the topmost clip only. Layers need the compositor.
class Preview : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(qint64 frame READ frame WRITE setFrame NOTIFY frameChanged)
    Q_PROPERTY(QString message READ message NOTIFY shown)

public:
    explicit Preview(QQuickItem* parent = nullptr);
    ~Preview() override;

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    qint64 frame() const { return frame_; }
    void setFrame(qint64);
    // Why there is no picture, or nothing.
    QString message() const { return message_; }
    // Frame that the current picture or message belongs to, -1 before the first.
    qint64 shownFrame() const { return shownFrame_; }
    // True when the newest request is on screen.
    bool settled() const { return wanted_ == published_; }

Q_SIGNALS:
    void editorChanged();
    void frameChanged();
    void shown();

protected:
    void geometryChange(const QRectF&, const QRectF&) override;
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;

private:
    struct Job {
        std::uint64_t number = 0;
        std::int64_t frame = 0;
        std::filesystem::path file; // empty if the clip has no usable file
        int stream = 0;
        Rational time;
        QSize box;
        std::stop_token stop;
    };
    struct Source {
        std::filesystem::path file;
        int stream;
        VideoReader reader;
    };

    void request();
    void publish(std::uint64_t number, std::int64_t frame, QImage, const QString& message);
    void work(std::stop_token);
    std::pair<QImage, QString> decode(const Job&);

    Editor* editor_ = nullptr;
    qint64 frame_ = 0;
    qint64 shownFrame_ = -1;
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
    std::list<Source> sources_; // worker only, most recent first
    std::jthread worker_;       // last, so that it starts after the rest
};

} // namespace librestory
