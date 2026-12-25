// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <condition_variable>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <vector>

namespace librestory {

class Timeline;

// Small pictures of files, read on a thread and in a media process of its own. Only what
// is on screen is wanted, so scrolling never builds a queue. The process ends when
// nothing is left to read.
class Thumbnails : public QObject {
    Q_OBJECT

public:
    static constexpr int height = 66; // enough for a scaled display
    static constexpr std::int64_t perSecond = 1024;
    static constexpr std::size_t most = 2000; // about 30 MB
    struct Key {
        std::filesystem::path file;
        int stream = 0;
        std::int64_t moment = 0; // in the file, see perSecond
        friend auto operator<=>(const Key&, const Key&) = default;
    };

    using QObject::QObject;
    ~Thumbnails() override;

    // The picture of this moment, or until it is there the nearest one of the same file.
    QImage nearest(const Key&) const;
    // Width divided by height, once a picture of the file is there.
    std::optional<double> shape(const std::filesystem::path&, int stream) const;
    // Replaces what this owner wanted before, most urgent first.
    void want(const void* owner, std::vector<Key>);
    // Reads nothing new for now, so that playback has the decoder for itself.
    void pause(bool);
    void clear();
    // Whether everything that is wanted was read.
    bool settled() const;

Q_SIGNALS:
    void grown();

private:
    struct Known {
        QImage image; // null if it cannot be read
        std::uint64_t used = 0;
    };
    std::optional<Key> next() const; // with the mutex
    void work(std::stop_token);

    mutable std::mutex mutex_;
    mutable std::uint64_t clock_ = 0;
    mutable std::map<Key, Known> known_;
    std::map<const void*, std::vector<Key>> wanted_;
    std::stop_source stop_;
    std::condition_variable_any changed_;
    bool paused_ = false;
    bool busy_ = false;
    std::jthread thread_; // last, so that it stops first
};

// Shows one picture of a file of the project, cut to the shape of the item.
class Thumbnail : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Timeline* timeline READ timeline WRITE setTimeline NOTIFY changed)
    Q_PROPERTY(QString file READ file WRITE setFile NOTIFY changed) // as stored in the project

public:
    explicit Thumbnail(QQuickItem* parent = nullptr);
    ~Thumbnail() override;
    Timeline* timeline() const { return timeline_; }
    void setTimeline(Timeline*);
    QString file() const { return file_; }
    void setFile(const QString&);
    bool filled() const { return !image_.isNull(); }

Q_SIGNALS:
    void changed();

protected:
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;

private:
    void look();

    QPointer<Timeline> timeline_;
    QString file_;
    std::optional<Thumbnails::Key> key_;
    QImage image_;
    bool fresh_ = false;
};

} // namespace librestory
