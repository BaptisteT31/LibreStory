// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/preview.hpp"

#include <QQuickWindow>
#include <QSGImageNode>
#include <algorithm>
#include <utility>

#include "core/plan/plan.hpp"

namespace librestory {
namespace {

constexpr std::size_t openSources = 4;
constexpr ReadLimits limits{.open = std::chrono::minutes{30}, .request = std::chrono::seconds{30}};

QString explain(Error error, const std::filesystem::path& file) {
    const QString name = QString::fromStdWString(file.filename().wstring());
    switch (error) {
    case Error::NotFound: return Preview::tr("%1 is missing").arg(name);
    case Error::NoPicture: return Preview::tr("%1 has no picture at this time").arg(name);
    case Error::WorkerStopped: return Preview::tr("%1 made the decoder stop").arg(name);
    case Error::UnsupportedMedia: return Preview::tr("%1 can no longer be read as video").arg(name);
    default: return Preview::tr("%1 could not be decoded here").arg(name);
    }
}

} // namespace

Preview::Preview(QQuickItem* parent) : QQuickItem(parent), media_(mediaServices()) {
    setFlag(ItemHasContents);
    worker_ = std::jthread([this](std::stop_token stop) { work(stop); });
}

Preview::~Preview() {
    reading_.request_stop();
    worker_.request_stop();
    worker_.join(); // nothing is published to this item after this line
}

void Preview::setEditor(Editor* editor) {
    if (editor == editor_) return;
    if (editor_) disconnect(editor_, nullptr, this, nullptr);
    editor_ = editor;
    if (editor_) connect(editor_, &Editor::changed, this, &Preview::request);
    Q_EMIT editorChanged();
    request();
}

void Preview::setFrame(qint64 frame) {
    if (frame == frame_) return;
    frame_ = frame;
    Q_EMIT frameChanged();
    request();
}

void Preview::setPlaying(bool playing) {
    if (playing == playing_) return;
    playing_ = playing;
    Q_EMIT playingChanged();
    if (playing_) request();
}

void Preview::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    if (now.size() != before.size()) request();
    update();
}

void Preview::request() {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    const qreal scale = window() ? window()->effectiveDevicePixelRatio() : 1;
    const QSize box = (size() * scale).toSize();
    if (!sequence || box.isEmpty()) return;
    if (project_ != editor_->project()) {
        project_ = editor_->project();
        reading_.request_stop();
        reading_ = {};
        {
            const std::lock_guard lock(mutex_);
            waiting_.reset();
            release_ = true;
        }
        wake_.notify_one();
    }
    const std::uint64_t number = ++wanted_;
    const auto plan = Plan::compile(*sequence, {frame_, frame_ + 1 + (playing_ ? lookahead : 0)});
    if (!plan || (*plan)->spans().front().video.empty()) return publish(number, frame_, {}, {});
    const auto target = [&](std::int64_t frame) {
        const Span* span = (*plan)->at(frame);
        if (span->video.empty()) return Target{};
        const Clip& clip = span->video.back().clip;
        const Asset& source = sequence->assets.at(clip.asset);
        const auto interval = (*plan)->source(clip, frame);
        // The middle of the frame, because containers round timestamps.
        return Target{editor_->mediaPath(source), source.stream, (interval.start + interval.end) / Rational{2}};
    };
    const Asset& asset = sequence->assets.at((*plan)->spans().front().video.back().clip.asset);
    Job job{number, frame_, target(frame_), {}, box, reading_.get_token()};
    if (playing_) {
        // Half of the cache, so that pictures stay until they are shown.
        const auto room = static_cast<std::int64_t>(cacheBytes / 2) / (std::int64_t{4} * box.width() * box.height());
        for (std::int64_t i = 1; i <= std::min(lookahead, room); ++i)
            if (auto next = target(frame_ + i); !next.file.empty()) job.next.push_back(std::move(next));
    }
    if (job.target.file.empty())
        return publish(number, frame_, {}, asset.file.empty() ? tr("This clip has no media file")
                                                              : tr("The media file is on a network path, which is not supported"));
    {
        const std::lock_guard lock(mutex_);
        waiting_ = std::move(job);
    }
    wake_.notify_one();
}

void Preview::publish(std::uint64_t number, std::int64_t frame, QImage image, const QString& message) {
    if (number <= published_) return;
    published_ = number;
    shownFrame_ = frame;
    message_ = message;
    image_ = std::move(image);
    newImage_ = true;
    Q_EMIT shown();
    update();
}

void Preview::work(std::stop_token stop) {
    while (true) {
        std::optional<Job> next;
        bool release = false;
        {
            std::unique_lock lock(mutex_);
            if (!wake_.wait(lock, stop, [&] { return waiting_ || release_; })) return;
            next = std::exchange(waiting_, std::nullopt);
            release = std::exchange(release_, false);
        }
        if (release) {
            sources_.clear();
            media_.close();
            media_.forgive();
        }
        if (!next) continue;
        const Job& job = *next;
        auto [image, message] = decode(job.target, job.box, job.stop);
        if (job.stop.stop_requested()) continue;
        QMetaObject::invokeMethod(this, [this, job = job, image, message] {
            if (!job.stop.stop_requested()) publish(job.number, job.frame, image, message);
        }, Qt::QueuedConnection);
        for (const Target& later : job.next) {
            if (stop.stop_requested() || superseded()) break;
            decode(later, job.box, job.stop);
        }
    }
}

bool Preview::superseded() {
    const std::lock_guard lock(mutex_);
    return waiting_ || release_;
}

std::pair<QImage, QString> Preview::decode(const Target& target, QSize box, std::stop_token stop) {
    // After a crash, the second try does without the GPU.
    const auto retry = [&](auto call) {
        auto result = call();
        if (!result && result.error() == Error::WorkerStopped && !stop.stop_requested()) return call();
        return result;
    };
    auto source = std::find_if(sources_.begin(), sources_.end(), [&](const Source& s) {
        return s.file == target.file && s.stream == target.stream;
    });
    if (source == sources_.end()) {
        auto opened = retry([&] { return RemoteVideo::open(media_, target.file, target.stream, stop, limits, Decoding{.hardware = true}); });
        if (!opened) return {{}, explain(opened.error(), target.file)};
        sources_.push_front({target.file, target.stream, std::move(opened).value(), ++openings_});
        if (sources_.size() > openSources) sources_.pop_back();
    } else {
        sources_.splice(sources_.begin(), sources_, source);
    }
    Source& current = sources_.front();
    RemoteVideo& reader = current.reader;
    const auto index = retry([&] { return reader.indexAt(target.time, stop); });
    if (!index) return {{}, explain(index.error(), target.file)};
    const auto key = [&](std::size_t i) { return Key{current.number, i, box.width(), box.height()}; };
    const std::size_t previous = std::exchange(current.last, *index);
    if (const auto cached = images_.find(key(*index))) return {*cached, {}};
    // A video only decodes forward. One step back prepares the next ones, so that
    // stepping or dragging backward does not decode the same pictures each time.
    const auto pictureBytes = static_cast<std::size_t>(box.width()) * static_cast<std::size_t>(box.height()) * 4;
    const std::size_t ahead = *index < previous && previous - *index <= 12 ? std::min<std::size_t>(11, cacheBytes / 2 / pictureBytes) : 0;
    QImage shown;
    for (std::size_t i = *index - std::min(*index, ahead); i <= *index; ++i) {
        if (i != *index && images_.find(key(i))) continue;
        const auto image = retry([&] { return reader.read(i, box.width(), box.height(), stop); });
        if (!image && i != *index) continue; // only the wanted picture has to exist
        if (!image) return {{}, explain(image.error(), target.file)};
        shown = QImage(reinterpret_cast<const uchar*>(image->pixels.data()), image->width, image->height,
                       image->width * 4, QImage::Format_RGB32).copy();
        images_.insert(key(i), shown, static_cast<std::size_t>(shown.sizeInBytes()));
    }
    return {shown, {}};
}

QSGNode* Preview::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<QSGImageNode*>(old);
    if (image_.isNull()) {
        delete node;
        return nullptr;
    }
    if (!node) {
        node = window()->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        newImage_ = true;
    }
    if (newImage_) node->setTexture(window()->createTextureFromImage(image_));
    newImage_ = false;
    const QSizeF size = QSizeF(image_.size()).scaled(boundingRect().size(), Qt::KeepAspectRatio);
    node->setRect(QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size));
    return node;
}

} // namespace librestory
