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
    case Error::UnsupportedMedia: return Preview::tr("%1 can no longer be read as video").arg(name);
    default: return Preview::tr("%1 could not be decoded here").arg(name);
    }
}

} // namespace

Preview::Preview(QQuickItem* parent) : QQuickItem(parent) {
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
    const auto plan = Plan::compile(*sequence, {frame_, frame_ + 1});
    if (!plan || (*plan)->spans().front().video.empty()) return publish(number, frame_, {}, {});
    const Clip& clip = (*plan)->spans().front().video.back().clip;
    const Asset& asset = sequence->assets.at(clip.asset);
    const auto interval = (*plan)->source(clip, frame_);
    Job job{number, frame_, editor_->mediaPath(asset), asset.stream,
            // The middle of the frame, because containers round timestamps.
            (interval.start + interval.end) / Rational{2}, box, reading_.get_token()};
    if (job.file.empty())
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
        if (release) sources_.clear();
        if (!next) continue;
        const Job& job = *next;
        auto [image, message] = decode(job);
        if (job.stop.stop_requested()) continue;
        QMetaObject::invokeMethod(this, [this, job = job, image, message] {
            if (!job.stop.stop_requested()) publish(job.number, job.frame, image, message);
        }, Qt::QueuedConnection);
    }
}

std::pair<QImage, QString> Preview::decode(const Job& job) {
    auto source = std::find_if(sources_.begin(), sources_.end(), [&](const Source& s) {
        return s.file == job.file && s.stream == job.stream;
    });
    if (source == sources_.end()) {
        auto opened = VideoReader::open(job.file, job.stream, job.stop, limits);
        if (!opened) return {{}, explain(opened.error(), job.file)};
        sources_.push_front({job.file, job.stream, std::move(opened).value()});
        if (sources_.size() > openSources) sources_.pop_back();
    } else {
        sources_.splice(sources_.begin(), sources_, source);
    }
    VideoReader& reader = sources_.front().reader;
    const auto index = reader.indexAt(job.time);
    if (!index) return {{}, explain(Error::NoPicture, job.file)};
    const auto picture = reader.read(*index, job.stop);
    if (!picture) return {{}, explain(picture.error(), job.file)};
    const auto image = toImage(*picture, reader.info(), job.box.width(), job.box.height());
    if (!image) return {{}, explain(image.error(), job.file)};
    return {QImage(reinterpret_cast<const uchar*>(image->pixels.data()), image->width, image->height,
                   image->width * 4, QImage::Format_RGB32).copy(),
            {}};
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
