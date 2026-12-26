// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/renderer.hpp"

#include <QFont>
#include <QImage>
#include <QGlyphRun>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QTextLayout>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <future>
#include <utility>

#include "engine/video/compose.hpp"
#include "engine/video/grade.hpp"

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

// In steps as fine as compose() uses. An exact product could overflow.
Rational fine(double share) { return Rational(std::llround(share * 65536), 65536); }

void fade(Placement& placement, double share) {
    if (share < 1) placement.opacity = fine(static_cast<double>(placement.opacity.num()) / static_cast<double>(placement.opacity.den()) * share);
}

std::optional<Cube> cubeOf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string content(std::size_t{1} << 20, 0);
    std::size_t size = 0;
    while (in.read(content.data() + size, static_cast<std::streamsize>(content.size() - size)), in.gcount() > 0) {
        size += static_cast<std::size_t>(in.gcount());
        if (size > largestCube) return std::nullopt;
        if (size == content.size()) content.resize(size * 2);
    }
    auto cube = readCube(std::string_view(content).substr(0, size));
    return cube ? std::optional(std::move(*cube)) : std::nullopt;
}

} // namespace

std::int64_t Renderer::bytes(QSize size) { return std::int64_t{4} * size.width() * size.height(); }

void Renderer::clear() {
    lanes_.clear();
    known_.clear();
    written_.clear();
    looks_.clear();
}

Renderer::Shared Renderer::draw(const Layers& layers, QSize size) {
    if (layers.pictures.empty()) return nullptr;
    // One picture that fills the canvas needs no copy.
    const auto& [only, placement, share, clip, cover, blend, wipe, mirrored, edge] = layers.pictures.front();
    if (layers.pictures.size() == 1 && !cover && !mirrored && !edge && blend == Blend::Normal && !only->transparent && placement == Placement{} && share == Rational{1} && QSize(only->width, only->height) == size) return only;
    std::vector<Drawing> drawings;
    for (auto layer = layers.pictures.rbegin(); layer != layers.pictures.rend(); ++layer)
        drawings.push_back({layer->image.get(), layer->placement, layer->share, layer->cover, layer->blend, layer->wipe, layer->mirrored, layer->edge});
    return std::make_shared<const Image>(compose(drawings, size.width(), size.height()));
}

Renderer::Targets Renderer::targets(const Sequence& sequence, const Plan& plan, std::int64_t frame, QSize size,
                                     const std::function<std::filesystem::path(const Asset&)>& mediaPath, const std::filesystem::path& looks) {
    Targets result;
    const auto& layers = plan.at(frame)->video;
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        const Clip clip = posed(sequence, layer->clip, frame);
        // Half a frame later, so that a fade over one frame shows it at half.
        Placement placement = clip.placement;
        fade(placement, faded(clip, static_cast<double>(frame - clip.frames.start) + 0.5));
        if (placement.opacity == Rational{0}) continue;
        const Asset& asset = sequence.assets.at(clip.asset);
        Target target{layer->track, mediaPath(asset), {}, asset.stream, {}, placement, {}, clip.id};
        target.side = layer->side;
        target.text = clip.text;
        target.cover = clip.cover;
        target.grade = clip.grade;
        target.blend = clip.blend;
        target.mirrored = clip.mirrored;
        target.edge = clip.edge;
        if (!clip.look.file.empty()) target.look = looks / std::u8string(clip.look.file.begin(), clip.look.file.end());
        target.strength = static_cast<double>(clip.look.strength.num()) / static_cast<double>(clip.look.strength.den());
        if (layer->partner) {
            target.partner = layer->partner;
            target.entering = !layer->leaving;
            const double entered = layer->entered(static_cast<double>(frame) + 0.5);
            target.share = layer->leaving ? 1 - entered : entered;
            const Clip& comes = layer->leaving ? std::ranges::find_if(layers, [&](const Layer& l) { return l.clip.id == layer->partner; })->clip : layer->clip;
            if (comes.crossing >= Crossing::PushRight) {
                // Both move by the same part of the canvas, so that they stay side by side.
                // Each is a picture of its own then.
                const bool back = comes.crossing == Crossing::PushLeft || comes.crossing == Crossing::PushUp;
                const Rational gone = fine(entered), by = layer->leaving ? gone : gone - Rational{1};
                Rational& moved = comes.crossing <= Crossing::PushLeft ? target.placement.x : target.placement.y;
                moved = back ? moved - by : moved + by;
                target.partner = {};
                target.share = 1;
                target.entering = false;
            } else if (comes.crossing != Crossing::Mix) {
                target.wipe = static_cast<Drawing::Wipe>(comes.crossing);
            }
        }
        if (target.empty())
            target.problem = asset.file.empty() ? tr("This clip has no media file")
                                                : tr("The media file is on a network path, which is not supported");
        target.time = pictureTime(sequence, clip, frame);
        double scale = static_cast<double>(clip.placement.scale.num()) / static_cast<double>(clip.placement.scale.den());
        // While the size changes, only a few sizes are read, so that the cache still helps.
        if (std::ranges::any_of(layer->clip.path, [&](const Pose& pose) { return pose.placement.scale != layer->clip.placement.scale; }))
            scale = std::exp2(std::ceil(std::log2(scale)));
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
            const auto& preparing = lane.second.preparing;
            if (preparing.valid() && preparing.wait_for(std::chrono::seconds{0}) != std::future_status::ready) return false;
            return std::ranges::none_of(targets, [&](const Target& target) { return std::pair{target.track, target.side} == lane.first; });
        });
    // Before any thread starts, because they read the map.
    for (const Target& target : targets)
        if (!target.file.empty()) {
            lanes_[{target.track, target.side}];
            if (!target.look.empty())
                if (auto& look = looks_[target.look]; !look) look = cubeOf(target.look);
        }
    const std::size_t sources = sourcesPerLane();
    const auto knownOf = [&](const Target& target) -> Known& {
        return known_[{target.file, target.stream, target.box.width(), target.box.height()}];
    };
    const auto fills = [&](const Target& target) {
        const auto& [known, transparent] = knownOf(target);
        const Image shape{known.width(), known.height(), {}, transparent};
        return !known.isEmpty() && target.grade.noGreen == Rational{0} && target.grade.noBlue == Rational{0} && covers({.picture = &shape, .placement = target.placement, .blend = target.blend, .edge = target.edge}, size.width(), size.height());
    };
    // Whether the target after this one is the other clip of a crossfade.
    const auto paired = [&](std::size_t i) {
        return targets[i].entering && i + 1 < targets.size() && targets[i + 1].clip == targets[i].partner && targets[i + 1].partner == targets[i].clip;
    };
    // A crossfade hides what is below if both of its pictures do.
    const auto hides = [&](std::size_t i, const auto& filled) {
        const auto full = [&](const Target& t) { return !t.drawn() && filled(t); };
        if (!targets[i].partner) return full(targets[i]);
        return i > 0 && paired(i - 1) && full(targets[i - 1]) && full(targets[i]);
    };
    for (std::size_t next = 0; next < targets.size();) {
        // Decode down to the first picture that hides the rest. The first time,
        // its size is not known yet, so the tracks below wait for it.
        std::size_t end = next;
        std::vector<std::future<std::pair<Shared, QString>>> results;
        for (bool last = false; end < targets.size() && !last; ++end) {
            const Target& target = targets[end];
            if (target.cover) {
                static const auto nothing = std::make_shared<const Image>(Image{1, 1, Pixels(1), true});
                results.push_back(std::async(std::launch::deferred, [] { return std::pair{nothing, QString()}; }));
                continue;
            }
            if (!target.text.content.empty()) {
                results.push_back(std::async(std::launch::deferred, [&] { return std::pair{write(target), QString()}; }));
                continue;
            }
            if (target.file.empty()) {
                results.push_back(std::async(std::launch::deferred, [&] { return std::pair{Shared{}, target.problem}; }));
                continue;
            }
            last = hides(end, [&](const Target& t) { return knownOf(t).size.isEmpty() ? t.placement.opacity == Rational{1} && t.blend == Blend::Normal : fills(t); });
            Lane& lane = lanes_.at({target.track, target.side});
            const auto* look = target.look.empty() ? nullptr : &looks_.at(target.look);
            const bool alone = last && next == end; // no thread for a single track
            results.push_back(std::async(alone ? std::launch::deferred : std::launch::async,
                                         [this, &lane, &target, look, sources, stop] { return read(lane, target, look && *look ? &**look : nullptr, sources, stop); }));
        }
        std::vector<Shared> pictures;
        for (std::size_t i = next; i < end; ++i) {
            auto [picture, problem] = results[i - next].get();
            if (layers.problem.isEmpty()) layers.problem = problem;
            if (picture) knownOf(targets[i]) = {{picture->width, picture->height}, picture->transparent};
            pictures.push_back(std::move(picture));
        }
        const auto there = [&](std::size_t i) { return i >= next && i < end && pictures[i - next]; };
        bool hidden = false;
        for (std::size_t i = next; i < end; ++i) {
            if (!there(i)) continue;
            const Target& target = targets[i];
            Layers::Picture picture{.image = pictures[i - next], .placement = target.placement, .clip = target.clip, .cover = target.cover, .blend = target.blend, .wipe = target.wipe, .mirrored = target.mirrored, .edge = target.edge};
            const bool above = paired(i) && there(i + 1), below = i > 0 && paired(i - 1) && there(i - 1);
            if (above) picture.share = fine(target.share);
            else if (!below) fade(picture.placement, target.share); // the other one is missing
            hidden = target.partner && !below ? false : hides(i, fills);
            layers.pictures.push_back(std::move(picture));
        }
        if (hidden) break;
        next = end;
    }
    return layers;
}

// The lines break at the same places at every size, because they are laid out on a
// canvas that is always 1000 high.
Renderer::Shared Renderer::write(const Target& target) {
    const auto found = std::ranges::find_if(written_, [&](const Written& w) { return w.text == target.text && w.box == target.box; });
    if (found != written_.end()) {
        written_.splice(written_.begin(), written_, found);
        return found->image;
    }
    const Text& text = target.text;
    QImage page(target.box, QImage::Format_ARGB32_Premultiplied);
    if (page.isNull()) return nullptr;
    page.fill(Qt::transparent);
    {
        QPainter painter(&page);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const double zoom = page.height() / 1000.;
        painter.scale(zoom, zoom);
        QFont font(text.font.empty() ? QStringLiteral("Segoe UI") : QString::fromStdString(text.font));
        font.setBold(text.bold);
        font.setPixelSize(std::max(1, static_cast<int>(std::lround(1000. * static_cast<double>(text.size.num()) / static_cast<double>(text.size.den())))));
        font.setHintingPreference(QFont::PreferNoHinting);
        font.setStyleStrategy(QFont::NoSubpixelAntialias);
        painter.setFont(font);
        const double width = page.width() / zoom, margin = width / 20;
        const QRectF room(margin, 0, width - 2 * margin, 1000);
        const int layout = Qt::AlignCenter | Qt::TextWordWrap | Qt::TextDontClip;
        const QString content = QString::fromStdString(text.content);
        if (text.box) {
            const double border = font.pixelSize() / 4.;
            const QRectF words = painter.boundingRect(room, layout, content); // empty without a pen
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 176));
            painter.drawRoundedRect(words.adjusted(-border, -border / 2, border, border / 2), border / 2, border / 2);
        }
        if (text.outline > Rational{0}) {
            // The same lines as drawText makes, which cannot give the shape of the letters.
            QTextLayout lines(QString(content).replace(QLatin1Char('\n'), QChar::LineSeparator), font, &page);
            QTextOption option(Qt::AlignHCenter);
            option.setWrapMode(QTextOption::WordWrap);
            lines.setTextOption(option);
            const double leading = QFontMetricsF(font, &page).leading();
            double height = -leading;
            lines.beginLayout();
            for (QTextLine line = lines.createLine(); line.isValid(); line = lines.createLine()) {
                line.setLineWidth(room.width());
                height = std::ceil(height + leading);
                line.setPosition({0, height});
                height += line.ascent() + line.descent(); // height() is rounded up
            }
            lines.endLayout();
            const QPointF corner(room.left(), (room.height() - height) / 2);
            QPainterPath letters;
            for (const QGlyphRun& run : lines.glyphRuns()) {
                const auto glyphs = run.glyphIndexes();
                const auto places = run.positions();
                for (qsizetype i = 0; i < glyphs.size(); ++i) letters.addPath(run.rawFont().pathForGlyph(glyphs[i]).translated(corner + places[i]));
            }
            // Half of the line is under the letters.
            const double wide = 2. * font.pixelSize() * static_cast<double>(text.outline.num()) / static_cast<double>(text.outline.den());
            painter.strokePath(letters, QPen(QColor::fromRgb(text.outlineColor), wide, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        }
        painter.setPen(QColor::fromRgb(text.color));
        painter.drawText(room, layout, content);
    }
    page.convertTo(QImage::Format_ARGB32);
    Image image{page.width(), page.height(), Pixels(static_cast<std::size_t>(page.width()) * static_cast<std::size_t>(page.height())), true};
    for (int y = 0; y < page.height(); ++y)
        std::copy_n(reinterpret_cast<const std::uint32_t*>(page.constScanLine(y)), page.width(), image.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(page.width()));
    written_.push_front({text, target.box, std::make_shared<const Image>(std::move(image))});
    if (written_.size() > 4) written_.pop_back();
    return written_.front().image;
}

std::size_t Renderer::sourcesPerLane() const { return lanes_.size() > 1 ? openSources / 2 : openSources; }

void Renderer::prepare(const Target& target, std::stop_token stop) {
    if (target.file.empty()) return;
    Lane& lane = lanes_[{target.track, target.side}];
    if (lane.prepared == target.clip) return;
    if (lane.preparing.valid() && lane.preparing.wait_for(std::chrono::seconds{0}) != std::future_status::ready) return;
    lane.prepared = target.clip;
    lane.preparing = std::async(std::launch::async, [this, &lane, target, sources = sourcesPerLane(), stop] { decode(lane, target, sources, stop); });
}

// The cache keeps the picture of the file, so that a change of its colors is quick.
std::pair<Renderer::Shared, QString> Renderer::read(Lane& lane, const Target& target, const Cube* look, std::size_t sources, std::stop_token stop) {
    auto result = decode(lane, target, sources, stop);
    if (result.first && target.grade != Grade{}) result.first = std::make_shared<const Image>(graded(*result.first, target.grade));
    if (result.first && look) result.first = std::make_shared<const Image>(looking(*result.first, *look, target.strength));
    else if (!target.look.empty() && result.second.isEmpty()) result.second = tr("The look %1 is missing or cannot be read").arg(QString::fromStdWString(target.look.filename().wstring()));
    return result;
}

std::pair<Renderer::Shared, QString> Renderer::decode(Lane& lane, const Target& target, std::size_t sourceLimit, std::stop_token stop) {
    const std::lock_guard lock(lane.mutex);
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
        if (sources.size() > sourceLimit) sources.pop_back();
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
