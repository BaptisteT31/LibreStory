// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/preview.hpp"

#include <QQuickWindow>
#include <QSGImageNode>
#include <algorithm>
#include <utility>

namespace librestory {
namespace {

// Without a copy. The picture lives as long as the last QImage.
QImage wrapped(std::shared_ptr<const Image> image) {
    auto* kept = new std::shared_ptr<const Image>(std::move(image));
    const Image& pixels = **kept;
    return QImage(reinterpret_cast<const uchar*>(pixels.pixels.data()), pixels.width, pixels.height, pixels.width * 4,
                  QImage::Format_RGB32, [](void* data) { delete static_cast<std::shared_ptr<const Image>*>(data); }, kept);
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

void Preview::setPlaying(bool playing) {
    if (playing == playing_) return;
    playing_ = playing;
    Q_EMIT playingChanged();
    if (playing_) request();
}

void Preview::setTimeline(Timeline* timeline) {
    if (timeline == timeline_) return;
    if (timeline_) disconnect(timeline_, nullptr, this, nullptr);
    timeline_ = timeline;
    if (timeline_) connect(timeline_, &Timeline::selectionChanged, this, &Preview::outlineChanged);
    Q_EMIT timelineChanged();
    Q_EMIT outlineChanged();
}

QRectF Preview::canvas() const {
    if (image_.isNull()) return {};
    const QSizeF size = QSizeF(image_.size()).scaled(boundingRect().size(), Qt::KeepAspectRatio);
    return {QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size};
}

QSizeF Preview::fitted() const {
    if (!timeline_) return {};
    const auto found = std::ranges::find_if(sizes_, [&](const auto& entry) { return entry.first == timeline_->selected(); });
    return found == sizes_.end() ? QSizeF() : QSizeF(found->second).scaled(canvas().size(), Qt::KeepAspectRatio);
}

void Preview::fit(bool fill) {
    if (!timeline_ || !editor_ || !editor_->sequence()) return;
    const auto found = std::ranges::find_if(sizes_, [&](const auto& entry) { return entry.first == timeline_->selected(); });
    const QVariantMap place = timeline_->placement();
    if (found == sizes_.end() || !place.contains(QStringLiteral("scale"))) return;
    // Shares of the canvas that the picture takes at a scale of 1.
    const double across = static_cast<double>(found->second.width()) / editor_->sequence()->width;
    const double down = static_cast<double>(found->second.height()) / editor_->sequence()->height;
    const double width = across / std::max(across, down), height = down / std::max(across, down);
    const auto part = [&](const char* name) { return place[QLatin1String(name)].toDouble() / 100; };
    const double left = part("left"), right = part("right"), top = part("top"), bottom = part("bottom");
    const double wide = 1 / (width * (1 - left - right)), tall = 1 / (height * (1 - top - bottom));
    double scale = fill ? std::max(wide, tall) : std::min(wide, tall);
    // Places are stored in thousandths and pictures have whole pixels. Never leave a gap.
    if (fill && scale > 1) scale *= 1.001;
    scale = std::min(100., (fill ? std::ceil(scale * 1000 - 1e-6) : std::floor(scale * 1000 + 1e-6)) / 1000);
    timeline_->placeAt(-50 * scale * width * (left - right), -50 * scale * height * (top - bottom), 100 * scale);
}

void Preview::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    if (now.size() != before.size()) request();
    Q_EMIT outlineChanged();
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
    const auto plan = Plan::compile(*sequence, {frame_, frame_ + 1 + (playing_ ? preparation : 0)});
    // The window enlarges a small canvas, which is cheaper than composing it larger.
    const QSize canvas(sequence->width, sequence->height);
    const QSize size = canvas.width() <= box.width() && canvas.height() <= box.height()
                           ? canvas : canvas.scaled(box, Qt::KeepAspectRatio).expandedTo({1, 1});
    if (!plan || (*plan)->spans().front().video.empty()) return publish(number, frame_, {}, {}, {});
    const auto pathOf = [this](const Asset& asset) { return editor_->mediaPath(asset); };
    Job job{number, frame_, Renderer::targets(*sequence, **plan, frame_, size, pathOf), {}, {}, size, reading_.get_token()};
    if (std::ranges::all_of(job.layers, [](const Renderer::Target& target) { return target.empty(); }))
        return publish(number, frame_, {}, job.layers.empty() ? QString() : job.layers.front().problem, {});
    if (playing_) {
        // Half of the cache, so that pictures stay until they are shown.
        std::int64_t room = Renderer::cacheBytes / 2;
        for (std::int64_t i = 1; i <= lookahead; ++i) {
            Renderer::Targets next = Renderer::targets(*sequence, **plan, frame_ + i, size, pathOf);
            for (const Renderer::Target& target : next) room -= Renderer::bytes(target.box);
            if (room < 0) break;
            if (!next.empty()) job.next.push_back(std::move(next));
        }
        for (const Span& span : (*plan)->spans()) {
            if (span.frames.start <= frame_ || std::ranges::none_of(span.video, [](const Layer& layer) { return bool(layer.partner); })) continue;
            for (Renderer::Target& target : Renderer::targets(*sequence, **plan, span.frames.start, size, pathOf))
                if (target.entering) job.soon.push_back(std::move(target));
            break;
        }
    }
    {
        const std::lock_guard lock(mutex_);
        waiting_ = std::move(job);
    }
    wake_.notify_one();
}

void Preview::publish(std::uint64_t number, std::int64_t frame, QImage image, const QString& message, Sizes sizes) {
    if (number <= published_) return;
    published_ = number;
    shownFrame_ = frame;
    message_ = message;
    image_ = std::move(image);
    newImage_ = true;
    sizes_ = std::move(sizes);
    Q_EMIT shown();
    Q_EMIT outlineChanged();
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
        if (release) renderer_.clear();
        if (!next) continue;
        const Job& job = *next;
        QImage image;
        QString message;
        Sizes sizes;
        {
            const auto layers = renderer_.visible(job.layers, job.size, job.stop);
            message = layers.problem;
            for (const auto& picture : layers.pictures) sizes.emplace_back(picture.clip, picture.cover ? job.size : picture.image->fullWidth ? QSize(picture.image->fullWidth, picture.image->fullHeight)
                                                                                                                : QSize(picture.image->width, picture.image->height));
            if (auto drawn = Renderer::draw(layers, job.size)) image = wrapped(std::move(drawn));
        }
        if (job.stop.stop_requested()) continue;
        for (const Renderer::Target& target : job.soon)
            if (std::ranges::none_of(job.layers, [&](const Renderer::Target& now) { return now.track == target.track && now.side == target.side; }))
                renderer_.prepare(target, job.stop);
        QMetaObject::invokeMethod(this, [this, job = job, image, message, sizes] {
            if (!job.stop.stop_requested()) publish(job.number, job.frame, image, message, sizes);
        }, Qt::QueuedConnection);
        for (const Renderer::Targets& later : job.next) {
            if (stop.stop_requested() || superseded()) break;
            renderer_.visible(later, job.size, job.stop);
        }
    }
}

bool Preview::superseded() {
    const std::lock_guard lock(mutex_);
    return waiting_ || release_;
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
    node->setRect(canvas());
    return node;
}

} // namespace librestory
