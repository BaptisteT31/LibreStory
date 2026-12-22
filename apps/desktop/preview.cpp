// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/preview.hpp"

#include <QQuickWindow>
#include <QSGImageNode>
#include <algorithm>
#include <future>
#include <utility>

#include "engine/video/compose.hpp"

namespace librestory {
namespace {

constexpr std::size_t openSources = 4; // on one track, or half with several tracks
constexpr int largestSide = 8192;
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

std::int64_t bytes(QSize size) { return std::int64_t{4} * size.width() * size.height(); }

// Without a copy. The picture lives as long as the last QImage.
QImage wrapped(Image image) {
    auto* kept = new Image(std::move(image));
    return QImage(reinterpret_cast<const uchar*>(kept->pixels.data()), kept->width, kept->height, kept->width * 4,
                  QImage::Format_RGB32, [](void* data) { delete static_cast<Image*>(data); }, kept);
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
    // The window enlarges a small canvas, which is cheaper than composing it larger.
    const QSize canvas(sequence->width, sequence->height);
    const QSize size = canvas.width() <= box.width() && canvas.height() <= box.height()
                           ? canvas : canvas.scaled(box, Qt::KeepAspectRatio).expandedTo({1, 1});
    if (!plan || (*plan)->spans().front().video.empty()) return publish(number, frame_, {}, {});
    Job job{number, frame_, targets(*sequence, **plan, frame_, size), {}, size, reading_.get_token()};
    if (std::ranges::all_of(job.layers, [](const Target& target) { return target.file.empty(); }))
        return publish(number, frame_, {}, job.layers.empty() ? QString() : job.layers.front().problem);
    if (playing_) {
        // Half of the cache, so that pictures stay until they are shown.
        std::int64_t room = cacheBytes / 2;
        for (std::int64_t i = 1; i <= lookahead; ++i) {
            Targets next = targets(*sequence, **plan, frame_ + i, size);
            for (const Target& target : next) room -= bytes(target.box);
            if (room < 0) break;
            if (!next.empty()) job.next.push_back(std::move(next));
        }
    }
    {
        const std::lock_guard lock(mutex_);
        waiting_ = std::move(job);
    }
    wake_.notify_one();
}

Preview::Targets Preview::targets(const Sequence& sequence, const Plan& plan, std::int64_t frame, QSize size) const {
    Targets result;
    const auto& layers = plan.at(frame)->video;
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        const Clip& clip = layer->clip;
        if (clip.placement.opacity == Rational{0}) continue;
        const Asset& asset = sequence.assets.at(clip.asset);
        Target target{layer->track, editor_->mediaPath(asset), {}, asset.stream, {}, clip.placement, {}};
        if (target.file.empty())
            target.problem = asset.file.empty() ? tr("This clip has no media file")
                                                : tr("The media file is on a network path, which is not supported");
        const auto interval = plan.source(clip, frame);
        // The middle of the frame, because containers round timestamps.
        target.time = (interval.start + interval.end) / Rational{2};
        const double scale = static_cast<double>(clip.placement.scale.num()) / static_cast<double>(clip.placement.scale.den());
        const auto side = [&](int pixels) { return std::clamp(static_cast<int>(pixels * scale + 0.5), 1, largestSide); };
        target.box = {side(size.width()), side(size.height())};
        result.push_back(std::move(target));
    }
    return result;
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
            lanes_.clear();
            sizes_.clear();
        }
        if (!next) continue;
        const Job& job = *next;
        QImage image;
        QString message;
        {
            auto [layers, problem] = visible(job.layers, job.size, job.stop);
            message = problem;
            std::vector<Drawing> drawings;
            for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) drawings.push_back({layer->first.get(), layer->second});
            if (!drawings.empty()) image = wrapped(compose(drawings, job.size.width(), job.size.height()));
        }
        if (job.stop.stop_requested()) continue;
        QMetaObject::invokeMethod(this, [this, job = job, image, message] {
            if (!job.stop.stop_requested()) publish(job.number, job.frame, image, message);
        }, Qt::QueuedConnection);
        for (const Targets& later : job.next) {
            if (stop.stop_requested() || superseded()) break;
            visible(later, job.size, job.stop);
        }
    }
}

bool Preview::superseded() {
    const std::lock_guard lock(mutex_);
    return waiting_ || release_;
}

std::pair<std::vector<std::pair<Preview::Shared, Placement>>, QString> Preview::visible(const Targets& targets, QSize size,
                                                                                        std::stop_token stop) {
    std::vector<std::pair<Shared, Placement>> layers;
    QString message;
    // Tracks that are not used now give their process back once there are many.
    if (lanes_.size() > std::max(openSources, targets.size()))
        std::erase_if(lanes_, [&](const auto& lane) {
            return std::ranges::none_of(targets, [&](const Target& target) { return target.track == lane.first; });
        });
    // Before any thread starts, because they read the map.
    for (const Target& target : targets)
        if (!target.file.empty()) lanes_[target.track];
    const auto sizeOf = [&](const Target& target) -> QSize& {
        return sizes_[{target.file, target.stream, target.box.width(), target.box.height()}];
    };
    const auto hides = [&](const Target& target) {
        const QSize known = sizeOf(target);
        const Image shape{known.width(), known.height(), {}};
        return covers({&shape, target.placement}, size.width(), size.height());
    };
    for (std::size_t next = 0; next < targets.size();) {
        // Decode down to the first picture that hides the rest. The first time,
        // its size is not known yet, so the tracks below wait for it.
        std::size_t end = next;
        std::vector<std::future<std::pair<Shared, QString>>> results;
        for (bool last = false; end < targets.size() && !last; ++end) {
            const Target& target = targets[end];
            if (target.file.empty()) {
                results.push_back(std::async(std::launch::deferred, [&] { return std::pair{Shared{}, target.problem}; }));
                continue;
            }
            last = sizeOf(target).isEmpty() ? target.placement.opacity == Rational{1} : hides(target);
            Lane& lane = lanes_.at(target.track);
            const bool alone = last && next == end; // no thread for a single track
            results.push_back(std::async(alone ? std::launch::deferred : std::launch::async,
                                         [this, &lane, &target, stop] { return decode(lane, target, stop); }));
        }
        bool hidden = false;
        for (std::size_t i = next; i < end; ++i) {
            auto [picture, problem] = results[i - next].get();
            if (message.isEmpty()) message = problem;
            if (!picture) continue;
            sizeOf(targets[i]) = {picture->width, picture->height};
            hidden = hides(targets[i]);
            layers.emplace_back(std::move(picture), targets[i].placement);
        }
        if (hidden) break;
        next = end;
    }
    return {std::move(layers), message};
}

std::pair<Preview::Shared, QString> Preview::decode(Lane& lane, const Target& target, std::stop_token stop) {
    auto& sources = lane.sources;
    const QSize box = target.box;
    // After a crash, the second try does without the GPU.
    const auto retry = [&](auto call) {
        auto result = call();
        if (!result && result.error() == Error::WorkerStopped && !stop.stop_requested()) return call();
        return result;
    };
    auto source = std::find_if(sources.begin(), sources.end(), [&](const Source& s) {
        return s.file == target.file && s.stream == target.stream;
    });
    if (source == sources.end()) {
        auto opened = retry([&] { return RemoteVideo::open(lane.media, target.file, target.stream, stop, limits, Decoding{.hardware = true}); });
        if (!opened) return {{}, explain(opened.error(), target.file)};
        sources.push_front({target.file, target.stream, std::move(opened).value(), ++openings_});
        if (sources.size() > (lanes_.size() > 1 ? openSources / 2 : openSources)) sources.pop_back();
    } else {
        sources.splice(sources.begin(), sources, source);
    }
    Source& current = sources.front();
    RemoteVideo& reader = current.reader;
    const auto index = retry([&] { return reader.indexAt(target.time, stop); });
    if (!index) return {{}, explain(index.error(), target.file)};
    const auto key = [&](std::size_t i) { return Key{current.number, i, box.width(), box.height()}; };
    const std::size_t previous = std::exchange(current.last, *index);
    if (const auto cached = images_.find(key(*index))) return {*cached, {}};
    // A video only decodes forward. One step back prepares the next ones, so that
    // stepping or dragging backward does not decode the same pictures each time.
    const std::size_t ahead = *index < previous && previous - *index <= 12 ? std::min<std::size_t>(11, cacheBytes / 2 / static_cast<std::size_t>(bytes(box))) : 0;
    Shared shown;
    for (std::size_t i = *index - std::min(*index, ahead); i <= *index; ++i) {
        if (i != *index && images_.find(key(i))) continue;
        auto image = retry([&] { return reader.read(i, box.width(), box.height(), stop); });
        if (!image && i != *index) continue; // only the wanted picture has to exist
        if (!image) return {{}, explain(image.error(), target.file)};
        shown = std::make_shared<const Image>(std::move(image).value());
        images_.insert(key(i), shown, shown->pixels.size() * 4);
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
