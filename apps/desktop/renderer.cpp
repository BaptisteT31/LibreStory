// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/renderer.hpp"

#include <algorithm>
#include <cmath>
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
    case Error::NotFound: return Renderer::tr("%1 is missing").arg(name);
    case Error::NoPicture: return Renderer::tr("%1 has no picture at this time").arg(name);
    case Error::WorkerStopped: return Renderer::tr("%1 made the decoder stop").arg(name);
    case Error::UnsupportedMedia: return Renderer::tr("%1 can no longer be read as video").arg(name);
    default: return Renderer::tr("%1 could not be decoded here").arg(name);
    }
}

} // namespace

std::int64_t Renderer::bytes(QSize size) { return std::int64_t{4} * size.width() * size.height(); }

void Renderer::clear() {
    lanes_.clear();
    sizes_.clear();
}

Renderer::Shared Renderer::draw(const Layers& layers, QSize size) {
    if (layers.pictures.empty()) return nullptr;
    // One picture that fills the canvas needs no copy.
    const auto& [only, placement] = layers.pictures.front();
    if (layers.pictures.size() == 1 && placement == Placement{} && QSize(only->width, only->height) == size) return only;
    std::vector<Drawing> drawings;
    for (auto layer = layers.pictures.rbegin(); layer != layers.pictures.rend(); ++layer)
        drawings.push_back({layer->first.get(), layer->second});
    return std::make_shared<const Image>(compose(drawings, size.width(), size.height()));
}

Renderer::Targets Renderer::targets(const Sequence& sequence, const Plan& plan, std::int64_t frame, QSize size,
                                     const std::function<std::filesystem::path(const Asset&)>& mediaPath) {
    Targets result;
    const auto& layers = plan.at(frame)->video;
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        const Clip& clip = layer->clip;
        // Half a frame later, so that a fade over one frame shows it at half.
        const double share = faded(clip, static_cast<double>(frame - clip.frames.start) + 0.5);
        Placement placement = clip.placement;
        if (share < 1) {
            // In steps as fine as compose() uses. An exact product could overflow.
            const double opacity = static_cast<double>(placement.opacity.num()) / static_cast<double>(placement.opacity.den());
            placement.opacity = Rational(std::llround(opacity * share * 65536), 65536);
        }
        if (placement.opacity == Rational{0}) continue;
        const Asset& asset = sequence.assets.at(clip.asset);
        Target target{layer->track, mediaPath(asset), {}, asset.stream, {}, placement, {}};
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

Renderer::Layers Renderer::visible(const Targets& targets, QSize size, std::stop_token stop) {
    Layers layers;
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
            if (layers.problem.isEmpty()) layers.problem = problem;
            if (!picture) continue;
            sizeOf(targets[i]) = {picture->width, picture->height};
            hidden = hides(targets[i]);
            layers.pictures.emplace_back(std::move(picture), targets[i].placement);
        }
        if (hidden) break;
        next = end;
    }
    return layers;
}

std::pair<Renderer::Shared, QString> Renderer::decode(Lane& lane, const Target& target, std::stop_token stop) {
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

} // namespace librestory
