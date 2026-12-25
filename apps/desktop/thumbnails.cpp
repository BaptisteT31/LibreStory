// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/thumbnails.hpp"

#include <QQuickWindow>
#include <QSGImageNode>
#include <algorithm>
#include <cstring>
#include <list>

#include "apps/desktop/media_service.hpp"
#include "apps/desktop/timeline.hpp"

namespace librestory {

Thumbnails::~Thumbnails() { clear(); }

QImage Thumbnails::nearest(const Key& key) const {
    const std::lock_guard lock(mutex_);
    const auto same = [&](const auto& place) { return place->first.file == key.file && place->first.stream == key.stream && !place->second.image.isNull(); };
    const auto after = known_.lower_bound(key);
    auto best = known_.end();
    if (after != known_.end() && same(after)) best = after;
    if (after != known_.begin())
        if (const auto before = std::prev(after); same(before) && (best == known_.end() || (best->first.moment != key.moment && key.moment - before->first.moment < best->first.moment - key.moment))) best = before;
    if (best == known_.end()) return {};
    best->second.used = ++clock_;
    return best->second.image;
}

std::optional<double> Thumbnails::shape(const std::filesystem::path& file, int stream) const {
    const std::lock_guard lock(mutex_);
    for (auto known = known_.lower_bound({file, stream, INT64_MIN}); known != known_.end() && known->first.file == file && known->first.stream == stream; ++known)
        if (const QImage& image = known->second.image; !image.isNull()) return static_cast<double>(image.width()) / image.height();
    return std::nullopt;
}

std::optional<Thumbnails::Key> Thumbnails::next() const {
    for (const auto& [owner, keys] : wanted_)
        for (const Key& key : keys)
            if (!known_.contains(key)) return key;
    return std::nullopt;
}

void Thumbnails::want(const void* owner, std::vector<Key> keys) {
    const std::lock_guard lock(mutex_);
    if (keys.empty()) wanted_.erase(owner);
    else wanted_[owner] = std::move(keys);
    if (!next()) return;
    if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token stop) { work(stop); });
    changed_.notify_one();
}

void Thumbnails::pause(bool paused) {
    const std::lock_guard lock(mutex_);
    paused_ = paused;
    changed_.notify_one();
}

void Thumbnails::clear() {
    const std::lock_guard lock(mutex_);
    stop_.request_stop();
    stop_ = std::stop_source{};
    wanted_.clear();
    known_.clear();
}

bool Thumbnails::settled() const {
    const std::lock_guard lock(mutex_);
    return !busy_ && !next();
}

void Thumbnails::work(std::stop_token end) {
    constexpr ReadLimits limits{.open = std::chrono::minutes{30}, .request = std::chrono::seconds{30}};
    constexpr std::size_t open = 2; // files at the same time
    struct Source {
        std::filesystem::path file;
        int stream;
        RemoteVideo reader;
    };
    MediaProcess media(mediaServices());
    std::list<Source> sources; // most recent first
    std::stop_token current;
    while (true) {
        Key key;
        {
            std::unique_lock lock(mutex_);
            const auto ready = [&] { return !paused_ && next().has_value(); };
            if (!ready()) {
                busy_ = false;
                lock.unlock();
                sources.clear();
                media.close();
                lock.lock();
            }
            if (!changed_.wait(lock, end, ready)) return;
            busy_ = true;
            key = *next();
            if (current != stop_.get_token()) { // another project
                current = stop_.get_token();
                media.forgive();
            }
        }
        QImage image;
        const auto read = [&]() -> Error {
            auto source = std::ranges::find_if(sources, [&](const Source& s) { return s.file == key.file && s.stream == key.stream; });
            if (source == sources.end()) {
                auto opened = RemoteVideo::open(media, key.file, key.stream, current, limits, Decoding{.hardware = true});
                if (!opened) return opened.error();
                sources.push_front({key.file, key.stream, std::move(opened).value()});
                if (sources.size() > open) sources.pop_back();
            } else {
                sources.splice(sources.begin(), sources, source);
            }
            RemoteVideo& reader = sources.front().reader;
            const auto index = reader.indexAt(Rational(key.moment, perSecond), current);
            if (!index) return index.error();
            const auto picture = reader.read(*index, 4 * height, height, current);
            if (!picture) return picture.error();
            image = QImage(picture->width, picture->height, picture->transparent ? QImage::Format_ARGB32 : QImage::Format_RGB32);
            for (int y = 0; y < image.height(); ++y)
                std::memcpy(image.scanLine(y), picture->pixels.data() + static_cast<std::ptrdiff_t>(y) * picture->width, static_cast<std::size_t>(picture->width) * 4);
            return {};
        };
        // The second time without the GPU, see MediaProcess.
        if (read() == Error::WorkerStopped && !current.stop_requested()) read();
        {
            const std::lock_guard lock(mutex_);
            if (current.stop_requested()) continue; // clear() forgot everything
            known_[key] = {image, ++clock_};
            if (known_.size() > most) {
                std::vector<std::uint64_t> uses;
                for (const auto& [other, known] : known_) uses.push_back(known.used);
                const auto middle = uses.begin() + static_cast<std::ptrdiff_t>(uses.size() / 2);
                std::ranges::nth_element(uses, middle);
                std::erase_if(known_, [&](const auto& known) { return known.second.used < *middle; });
            }
        }
        Q_EMIT grown();
    }
}

Thumbnail::Thumbnail(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    connect(this, &Thumbnail::changed, this, &Thumbnail::look);
}

Thumbnail::~Thumbnail() {
    if (timeline_) timeline_->thumbnails().want(this, {});
}

void Thumbnail::setTimeline(Timeline* timeline) {
    if (timeline == timeline_) return;
    if (timeline_) {
        disconnect(&timeline_->thumbnails(), nullptr, this, nullptr);
        timeline_->thumbnails().want(this, {});
    }
    timeline_ = timeline;
    if (timeline_) connect(&timeline_->thumbnails(), &Thumbnails::grown, this, [this] { if (image_.isNull()) look(); });
    Q_EMIT changed();
}

void Thumbnail::setFile(const QString& file) {
    if (file == file_) return;
    file_ = file;
    image_ = {};
    Q_EMIT changed();
}

void Thumbnail::look() {
    if (!timeline_) return;
    key_ = timeline_->thumbnailOf(file_);
    timeline_->thumbnails().want(this, key_ ? std::vector{*key_} : std::vector<Thumbnails::Key>{});
    if (key_) image_ = timeline_->thumbnails().nearest(*key_);
    fresh_ = true;
    update();
}

QSGNode* Thumbnail::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<QSGImageNode*>(old);
    if (image_.isNull() || width() <= 0 || height() <= 0) {
        delete node;
        return nullptr;
    }
    if (!node) {
        node = window()->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        fresh_ = true;
    }
    if (fresh_) node->setTexture(window()->createTextureFromImage(image_));
    fresh_ = false;
    const QSizeF part = size().scaled(image_.size(), Qt::KeepAspectRatio);
    node->setSourceRect({QPointF((image_.width() - part.width()) / 2, (image_.height() - part.height()) / 2), part});
    node->setRect(boundingRect());
    return node;
}

} // namespace librestory
