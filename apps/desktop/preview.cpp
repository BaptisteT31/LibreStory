// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/preview.hpp"

#include <QQuickWindow>
#include <QSGImageNode>
#include <algorithm>
#include <cmath>
#include <numbers>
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

void Preview::square() {
    if (const QSizeF size = fitted(); !size.isEmpty()) timeline_->square(size.width(), size.height());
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
    // The visible part and the canvas, each with the sides of the other if it is turned.
    const double turn = place[QStringLiteral("turn")].toDouble() * std::numbers::pi / 180, cosine = std::cos(turn), sine = std::sin(turn);
    const double canvasWide = editor_->sequence()->width, canvasTall = editor_->sequence()->height;
    const auto around = [&](double w, double h) { return std::pair{w * std::abs(cosine) + h * std::abs(sine), w * std::abs(sine) + h * std::abs(cosine)}; };
    const double partWide = width * canvasWide * (1 - left - right), partTall = height * canvasTall * (1 - top - bottom);
    const auto [boxWide, boxTall] = around(partWide, partTall);
    const auto [needWide, needTall] = around(canvasWide, canvasTall);
    double scale = fill ? std::max(needWide / partWide, needTall / partTall) : std::min(canvasWide / boxWide, canvasTall / boxTall);
    // Places are stored in thousandths and pictures have whole pixels. Never leave a gap.
    if (fill && scale > 1) scale *= 1.001;
    scale = std::min(100., (fill ? std::ceil(scale * 1000 - 1e-6) : std::floor(scale * 1000 + 1e-6)) / 1000);
    const double x = width * canvasWide * (left - right), y = height * canvasTall * (top - bottom); // twice the middle of the part
    timeline_->placeAt(-50 * scale * (x * cosine - y * sine) / canvasWide, -50 * scale * (x * sine + y * cosine) / canvasTall, 100 * scale);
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
            ready_.clear();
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
    const auto looks = editor_->looks();
    Job job{number, {frame_, Renderer::targets(*sequence, **plan, frame_, size, pathOf, looks)}, {}, {}, size, reading_.get_token(), sequence};
    if (std::ranges::all_of(job.now.layers, [](const Renderer::Target& target) { return target.empty(); }))
        return publish(number, frame_, {}, job.now.layers.empty() ? QString() : job.now.layers.front().problem, {});
    if (playing_) {
        // Half of the cache, so that pictures stay until they are shown.
        std::int64_t room = Renderer::cacheBytes / 2;
        for (std::int64_t i = 1; i <= lookahead; ++i) {
            Renderer::Targets next = Renderer::targets(*sequence, **plan, frame_ + i, size, pathOf, looks);
            for (const Renderer::Target& target : next) room -= Renderer::bytes(target.box);
            if (next.size() > 1) room -= Renderer::bytes(size); // the composed picture
            if (room < 0) break;
            if (!next.empty()) job.next.push_back({frame_ + i, std::move(next)});
        }
        for (const Span& span : (*plan)->spans()) {
            if (span.frames.start <= frame_ || std::ranges::none_of(span.video, [](const Layer& layer) { return bool(layer.partner); })) continue;
            for (Renderer::Target& target : Renderer::targets(*sequence, **plan, span.frames.start, size, pathOf, looks))
                if (target.entering) job.soon.push_back(std::move(target));
            break;
        }
    }
    std::optional<Ready> found;
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(ready_, [&](const Ready& r) { return r.sequence != sequence || r.size != size || r.frame < frame_ || r.frame > frame_ + lookahead; });
        const auto now = std::ranges::find(ready_, frame_, &Ready::frame);
        if (now != ready_.end()) {
            found = std::move(*now);
            ready_.erase(now);
        }
        if (!playing_) ready_.clear();
        job.done = found.has_value();
        waiting_ = std::move(job);
    }
    wake_.notify_one();
    if (found) publish(number, frame_, found->image, {}, std::move(found->sizes));
}

std::size_t Preview::prepared() {
    const std::lock_guard lock(mutex_);
    return ready_.size();
}

Preview::Finished Preview::stored(const Moment& moment, const Job& job) {
    const std::lock_guard lock(mutex_);
    const auto found = std::ranges::find_if(ready_, [&](const Ready& r) { return r.sequence == job.sequence && r.size == job.size && r.frame == moment.frame; });
    return found == ready_.end() ? Finished{} : Finished{found->image, {}, found->sizes};
}

Preview::Finished Preview::finish(const Moment& moment, const Job& job) {
    const auto layers = renderer_.visible(moment.layers, job.size, job.stop);
    Sizes sizes;
    for (const auto& picture : layers.pictures) sizes.emplace_back(picture.clip, picture.cover ? job.size : picture.image->fullWidth ? QSize(picture.image->fullWidth, picture.image->fullHeight)
                                                                                                        : QSize(picture.image->width, picture.image->height));
    auto drawn = Renderer::draw(layers, job.size);
    return {drawn ? wrapped(std::move(drawn)) : QImage(), layers.problem, std::move(sizes)};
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
        if (!job.done) {
            // It may have been the last one that was prepared.
            auto result = stored(job.now, job);
            if (std::get<0>(result).isNull()) result = finish(job.now, job);
            const auto& [image, message, sizes] = result;
            if (job.stop.stop_requested()) continue;
            QMetaObject::invokeMethod(this, [this, number = job.number, frame = job.now.frame, stopped = job.stop, image = image, message = message, sizes = sizes] {
                if (!stopped.stop_requested()) publish(number, frame, image, message, sizes);
            }, Qt::QueuedConnection);
        }
        for (const Renderer::Target& target : job.soon)
            if (std::ranges::none_of(job.now.layers, [&](const Renderer::Target& now) { return now.track == target.track && now.side == target.side; }))
                renderer_.prepare(target, job.stop);
        for (const Moment& later : job.next) {
            if (stop.stop_requested() || superseded()) break;
            if (!std::get<0>(stored(later, job)).isNull()) continue;
            const auto [image, message, sizes] = finish(later, job);
            if (image.isNull() || !message.isEmpty()) continue; // tried again when its time comes
            const std::lock_guard lock(mutex_);
            if (!job.stop.stop_requested()) ready_.push_back({job.sequence, later.frame, job.size, image, sizes});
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
