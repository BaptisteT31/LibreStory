// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QQuickItem>
#include <atomic>
#include <condition_variable>
#include <list>
#include <map>
#include <mutex>
#include <tuple>

#include "apps/desktop/editor.hpp"
#include "apps/desktop/media_service.hpp"
#include "core/plan/plan.hpp"
#include "core/runtime/lease_cache.hpp"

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
    static constexpr std::size_t cacheBytes = 256u << 20;
    static constexpr std::int64_t lookahead = 8; // frames
    struct Target {
        TrackId track;
        std::filesystem::path file; // empty if the clip has no usable file
        QString problem;            // the reason
        int stream = 0;
        Rational time;
        Placement placement;
        QSize box; // largest size at which the whole picture is needed
    };
    using Targets = std::vector<Target>; // top to bottom
    struct Job {
        std::uint64_t number = 0;
        std::int64_t frame = 0;
        Targets layers;
        std::vector<Targets> next;
        QSize size;
        std::stop_token stop;
    };
    struct Source {
        std::filesystem::path file;
        int stream;
        RemoteVideo reader;
        std::uint64_t number; // tells apart two openings of one file
        std::size_t last = 0; // picture of the previous request
    };
    // One for each track: tracks decode at the same time, and two of them can use
    // different times of one file.
    struct Lane {
        MediaProcess media{mediaServices()};
        std::list<Source> sources; // most recent first
    };
    using Shared = std::shared_ptr<const Image>;
    using Key = std::tuple<std::uint64_t, std::size_t, int, int>; // opening, picture, box

    void request();
    void publish(std::uint64_t number, std::int64_t frame, QImage, const QString& message);
    void work(std::stop_token);
    Targets targets(const Sequence&, const Plan&, std::int64_t frame, QSize size) const;
    // The layers that can be seen, top to bottom, and why others are missing.
    std::pair<std::vector<std::pair<Shared, Placement>>, QString> visible(const Targets&, QSize, std::stop_token);
    // Runs on several threads, each with its own lane.
    std::pair<Shared, QString> decode(Lane&, const Target&, std::stop_token);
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
    // Worker only.
    std::map<TrackId, Lane> lanes_;
    std::map<std::tuple<std::filesystem::path, int, int, int>, QSize> sizes_; // of a picture, by file, stream and box
    std::atomic<std::uint64_t> openings_ = 0;
    LeaseCache<Key, Shared> images_{cacheBytes};
    std::jthread worker_;       // last, so that it starts after the rest
};

} // namespace librestory
