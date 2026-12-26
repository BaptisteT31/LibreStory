// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/timeline.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QStyleHints>
#include <QGuiApplication>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

#include "apps/desktop/curve.hpp"
#include "core/edit/subtitles.hpp"
#include "engine/audio/leveler.hpp"
#include "engine/audio/loudness.hpp"

namespace librestory {
namespace {

constexpr std::pair<const char*, Rational Placement::*> fields[] = {
    {"x", &Placement::x}, {"y", &Placement::y}, {"scale", &Placement::scale}, {"opacity", &Placement::opacity},
    {"left", &Placement::left}, {"right", &Placement::right}, {"top", &Placement::top}, {"bottom", &Placement::bottom}};

struct Box {
    QRectF rect;
    QColor color;
};

constexpr qreal strip = 6; // of the color of the track, below the pictures of a clip

double real(const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); }

// What the timeline draws, from back to front. The textures live as long as they are used.
struct Drawn : QSGTransformNode {
    Drawn() {
        for (QSGNode& layer : layers) appendChildNode(&layer);
    }
    ~Drawn() override { removeAllChildNodes(); }
    enum Layer { Back, Film, Names, Front, Count };
    // That renderer loses the position of children under a plain QSGNode.
    struct Part : QSGTransformNode {
        Part() { setFlag(OwnedByParent, false); }
    };
    std::array<Part, Count> layers;
    std::map<qint64, std::unique_ptr<QSGTexture>> textures; // by QImage::cacheKey()
    std::map<QString, QImage> names;
    qreal ratio = 0; // of the names
};

// A child for each item, made or reused.
template <class Node, class Items>
void fill(QSGNode& layer, const Items& items, auto&& create, auto&& set) {
    QSGNode* next = layer.firstChild();
    for (const auto& item : items) {
        const bool known = next != nullptr;
        Node* node = known ? static_cast<Node*>(next) : create();
        if (known) next = next->nextSibling();
        set(*node, item);
        if (!known) layer.appendChildNode(node); // complete, because the software renderer looks at it at once
    }
    while (next) {
        QSGNode* unused = next;
        next = next->nextSibling();
        layer.removeChildNode(unused);
        delete unused;
    }
}

QImage written(const QString& name, qreal ratio) {
    QFont font = QGuiApplication::font();
    font.setPixelSize(11);
    const QFontMetricsF metrics(font);
    const QSizeF size(std::ceil(std::min(600., metrics.horizontalAdvance(name))) + 8, 15);
    QImage image((size * ratio).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(QColor(0x10, 0x14, 0x18, 0xb0));
    QPainter painter(&image);
    painter.setFont(font);
    painter.setPen(QColor(0xf1, 0xf4, 0xf7));
    painter.drawText(QRectF({4, 0}, size), Qt::AlignVCenter | Qt::AlignLeft, name);
    return image;
}

} // namespace

Timeline::Timeline(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    setAcceptHoverEvents(true);
    setAcceptedMouseButtons(Qt::LeftButton);
    setClip(true);
    setActiveFocusOnTab(true);
    connect(&thumbnails_, &Thumbnails::grown, this, [this] {
        update();
        if (!posted_) poster();
    });
    connect(&waveforms_, &Waveforms::grown, this, [this] {
        update();
        const auto current = chosen();
        const auto shape = current ? shapes_.find(current->clip.asset) : shapes_.end();
        if (shape != shapes_.end() && shape->second && shape->second->whole()) Q_EMIT selectionChanged(); // its loudness is known now
    });
}

void Timeline::setEditor(Editor* editor) {
    if (editor == editor_) return;
    if (editor_) disconnect(editor_, nullptr, this, nullptr);
    editor_ = editor;
    if (editor_) connect(editor_, &Editor::changed, this, &Timeline::refresh);
    Q_EMIT editorChanged();
    refresh();
}

void Timeline::refresh() {
    forgetSilences(); // the edit can have moved them
    if (editor_ && project_ != editor_->project()) {
        project_ = editor_->project();
        markIn_ = markOut_ = -1;
        gapTrack_ = {};
        copies_.clear(); // they name files of the project before
        scroll_ = 0;
        waveforms_.clear();
        thumbnails_.clear();
        posted_ = false;
    }
    listen();
    // The closed gap is gone, and a new one at the same place was not chosen.
    if (!chosenGap()) gapTrack_ = {};
    // An undo or a removal can take the selected clip away.
    bool found = false;
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr)
        for (const auto& track : sequence->tracks)
            for (const auto& clip : track->clips)
                if (clip.id == selected_) {
                    found = true;
                    selectedLink_ = clip.link;
                }
    if (!found) {
        selected_ = {};
        selectedLink_ = {};
        grabbed_.reset();
        drag_ = 0;
        snapped_.reset();
        dragTrack_.reset();
    }
    refreshOthers();
    Q_EMIT tracksChanged();
    Q_EMIT scrollChanged();
    setScroll(scroll_); // a track can be gone
    Q_EMIT selectionChanged();
    Q_EMIT viewChanged();
    update();
}

void Timeline::listen() {
    shapes_.clear();
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr)
        for (const auto& track : sequence->tracks) {
            if (track->kind != TrackKind::Audio) continue;
            for (const auto& clip : track->clips) {
                const auto [place, added] = shapes_.try_emplace(clip.asset);
                if (!added) continue;
                const Asset& asset = sequence->assets.at(clip.asset);
                if (const auto file = asset.file.empty() ? std::filesystem::path{} : editor_->mediaPath(asset); !file.empty())
                    place->second = waveforms_.of({file, asset.stream});
            }
        }
}

double Timeline::loudness(const Sequence& sequence, const Clip& clip, double from, double to, double factor) const {
    const auto shape = shapes_.find(clip.asset);
    if (shape == shapes_.end() || !shape->second) return 0;
    const auto head = static_cast<double>(clip.frames.start);
    const double one = sourceAt(sequence, clip, from - head), other = sourceAt(sequence, clip, to - head);
    // The shape holds square roots, which leave quiet sounds visible.
    return std::min(1., shape->second->peak(std::min(one, other), std::max(one, other)) * std::sqrt(real(clip.levels.volume) * factor));
}

void Timeline::setPlaying(bool playing) {
    if (playing == playing_) return;
    playing_ = playing;
    thumbnails_.pause(playing);
    Q_EMIT playingChanged();
}

std::optional<Thumbnails::Key> Timeline::thumbnailOf(const QString& file) const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence || editor_->missing().contains(file)) return std::nullopt;
    const std::string name = file.toStdString();
    for (const auto& [id, asset] : sequence->assets) {
        if (asset.file != name) continue;
        const auto place = editor_->mediaPath(asset);
        if (place.empty()) return std::nullopt;
        if (asset.start == Rational{-stillSeconds}) return Thumbnails::Key{place, asset.stream, 0};
        // Not the very start, which is often black.
        const double start = real(asset.start), length = real(asset.end) - start;
        return Thumbnails::Key{place, asset.stream, static_cast<std::int64_t>(std::ceil((start + std::min(2., length / 10)) * Thumbnails::perSecond))};
    }
    return std::nullopt;
}

QString Timeline::label(const Sequence& sequence, const Clip& clip) const {
    if (clip.cover) return clip.cover.blur == Rational{0} ? tr("Plain black") : tr("Blur");
    if (!clip.text.content.empty()) return QString::fromStdString(clip.text.content).simplified();
    QString name = QString::fromStdString(sequence.assets.at(clip.asset).file).section(QLatin1Char('/'), -1);
    if (name.isEmpty() || held(clip)) return name;
    const auto percent = [](const Rational& speed) { return QLocale().toString(100 * real(speed), 'g', 4); };
    if (clip.ramp != Rational{0}) name += QStringLiteral("  %1 \u2192 %2 %").arg(percent(clip.speed), percent(endSpeed(clip)));
    else if (clip.speed != Rational{1}) name += QStringLiteral("  %1 %").arg(percent(clip.speed));
    if (clip.reversed) name += QStringLiteral("  \u25c0");
    return name;
}

void Timeline::film(const Sequence& sequence, const Clip& clip, const QRectF& frame, qreal shift, std::vector<Tile>& tiles, std::vector<Thumbnails::Key>& wanted) const {
    const Asset& asset = sequence.assets.at(clip.asset);
    if (asset.file.empty() || frame.width() < 8) return;
    const auto file = editor_->mediaPath(asset);
    if (file.empty()) return;
    const qreal wide = std::clamp(frame.height() * thumbnails_.shape(file, asset.stream).value_or(16. / 9), 12., 4 * frame.height());
    const double step = real(std::max(clip.speed, endSpeed(clip))) / real(sequence.rate);
    const auto head = static_cast<double>(clip.frames.start), length = static_cast<double>(clip.frames.end) - head;
    // The moments lie on a grid that changes only with every second doubling of the zoom, so
    // most of them are known after a small change of the view.
    const auto grid = static_cast<std::int64_t>(std::exp2(std::max(0., std::floor(std::log2(std::max(1., wide / zoom_ * step * Thumbnails::perSecond))))));
    const auto first = static_cast<std::int64_t>(std::ceil(real(asset.start) * Thumbnails::perSecond));
    const qreal left = (head + shift - origin_) * zoom_;
    const qreal low = std::max(frame.left(), 0.), high = std::min(frame.right(), width());
    for (auto i = static_cast<std::int64_t>(std::floor((low - left) / wide)); left + static_cast<qreal>(i) * wide < high; ++i) {
        const QRectF tile(left + static_cast<qreal>(i) * wide, frame.top(), wide, frame.height());
        const QRectF shown = tile.intersected(QRectF(QPointF(low, frame.top()), QPointF(high, frame.bottom())));
        if (shown.isEmpty()) continue;
        const double frames = std::clamp(static_cast<double>(i) * wide / zoom_, 0., std::max(0., length - 1));
        const double moment = sourceAt(sequence, clip, clip.reversed ? frames + 1 : frames) * Thumbnails::perSecond;
        Thumbnails::Key key{file, asset.stream, 0};
        if (asset.start != Rational{-stillSeconds}) key.moment = std::max(first, static_cast<std::int64_t>(std::floor(moment / static_cast<double>(grid))) * grid);
        if (const QImage image = thumbnails_.nearest(key); !image.isNull()) {
            const qreal scale = image.width() / wide;
            tiles.push_back({shown, {(shown.left() - tile.left()) * scale, 0, shown.width() * scale, static_cast<qreal>(image.height())}, image});
        }
        if (wanted.empty() || wanted.back() != key) wanted.push_back(std::move(key));
    }
}

qreal Timeline::framesPerSecond() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return 25;
    return static_cast<qreal>(sequence->rate.num()) / static_cast<qreal>(sequence->rate.den());
}

QStringList Timeline::trackNames() const {
    QStringList names;
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr) {
        const auto order = lines(*sequence);
        auto video = std::count_if(order.begin(), order.end(),
                                   [&](std::size_t t) { return sequence->tracks[t]->kind == TrackKind::Video; });
        int audio = 0;
        for (const std::size_t t : order)
            names.append(sequence->tracks[t]->kind == TrackKind::Video ? QStringLiteral("V%1").arg(video--)
                                                                       : QStringLiteral("A%1").arg(++audio));
    }
    return names;
}

QVariantList Timeline::trackStates() const {
    QVariantList states;
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr)
        for (const std::size_t t : lines(*sequence)) {
            const Track& track = *sequence->tracks[t];
            states.append(QVariantMap{{QStringLiteral("picture"), track.kind == TrackKind::Video}, {QStringLiteral("locked"), track.state.locked},
                                      {QStringLiteral("muted"), track.state.muted}, {QStringLiteral("solo"), track.state.solo}});
        }
    return states;
}

void Timeline::toggleTrack(int line, const QString& field) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence || line < 0 || static_cast<std::size_t>(line) >= sequence->tracks.size()) return;
    const Track& track = *sequence->tracks[lines(*sequence)[static_cast<std::size_t>(line)]];
    TrackState state = track.state;
    if (field == QStringLiteral("locked")) state.locked = !state.locked;
    else if (field == QStringLiteral("muted")) state.muted = !state.muted;
    else if (field == QStringLiteral("solo")) state.solo = !state.solo;
    else return;
    editor_->setState(track.id, state);
}

std::vector<std::size_t> Timeline::lines(const Sequence& sequence) {
    std::vector<std::size_t> order;
    for (std::size_t t = sequence.tracks.size(); t-- > 0;)
        if (sequence.tracks[t]->kind == TrackKind::Video) order.push_back(t);
    for (std::size_t t = 0; t < sequence.tracks.size(); ++t)
        if (sequence.tracks[t]->kind == TrackKind::Audio) order.push_back(t);
    return order;
}

std::int64_t Timeline::frameAt(qreal x) const { return static_cast<std::int64_t>(std::floor(origin_ + x / zoom_)); }

QPointF Timeline::position(std::int64_t frame, std::size_t track) const {
    const auto order = lines(*editor_->sequence());
    const auto line = std::find(order.begin(), order.end(), track) - order.begin();
    return {(static_cast<qreal>(frame) - origin_) * zoom_, (static_cast<qreal>(line) + .5) * row - scroll_};
}

std::optional<Timeline::Hit> Timeline::hit(QPointF point) const {
    const auto track = trackAt(point.y());
    if (!track) return std::nullopt;
    for (const auto& clip : editor_->sequence()->tracks[*track]->clips)
        if (clip.frames.contains(frameAt(point.x()))) return Hit{*track, clip};
    return std::nullopt;
}

std::optional<std::size_t> Timeline::trackAt(qreal y) const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence || y < 0) return std::nullopt;
    const auto line = static_cast<std::size_t>((y + scroll_) / row);
    if (line >= sequence->tracks.size()) return std::nullopt;
    return lines(*sequence)[line];
}

std::optional<Timeline::Gap> Timeline::chosenGap() const {
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr; sequence && gapTrack_)
        for (std::size_t t = 0; t < sequence->tracks.size(); ++t)
            if (sequence->tracks[t]->id == gapTrack_)
                if (const auto frames = gapAt(*sequence->tracks[t], gapFrame_)) return Gap{t, *frames};
    return std::nullopt;
}

// A narrow clip keeps most of its width for moving.
// The selected clip also has a handle at the end of each fade.
Timeline::Edge Timeline::edgeAt(const Clip& clip, QPointF point) const {
    const qreal x = point.x();
    if (clip.id == selected_) {
        // On top of each other, only the fade that is there can be made shorter.
        const bool in = clip.levels.fadeIn > 0;
        for (const Edge fade : {in ? Edge::FadeIn : Edge::FadeOut, in ? Edge::FadeOut : Edge::FadeIn})
            if (const QRectF box = handle(clip, fade); !box.isEmpty() && box.adjusted(-2, -4, 2, 3).contains(x, std::fmod(point.y() + scroll_, row))) return fade;
    }
    if (pointAt(clip, point)) return Edge::Point;
    const qreal left = (static_cast<qreal>(clip.frames.start) - origin_) * zoom_, right = (static_cast<qreal>(clip.frames.end) - origin_) * zoom_;
    const qreal reach = std::min(grip, (right - left) / 4);
    return x - left < reach ? Edge::Head : right - x < reach ? Edge::Tail : Edge::None;
}

QRectF Timeline::handle(const Clip& clip, Edge fade) const {
    const qreal left = (static_cast<qreal>(clip.frames.start) - origin_) * zoom_, right = (static_cast<qreal>(clip.frames.end) - origin_) * zoom_;
    if (right - left < 5 * knob) return {};
    const qreal x = fade == Edge::FadeIn ? std::min(left + static_cast<qreal>(clip.levels.fadeIn) * zoom_, right - knob)
                                         : std::max(right - static_cast<qreal>(clip.levels.fadeOut) * zoom_ - knob, left);
    return {x, 5, knob, knob};
}

std::vector<Rational> Timeline::moments(const Clip& clip) {
    std::vector<Rational> all;
    for (const Pose& pose : clip.path) all.push_back(pose.at);
    for (const VolumePoint& point : clip.levels.line) all.push_back(point.at);
    return all;
}

std::optional<std::size_t> Timeline::pointAt(const Clip& clip, QPointF point) const {
    const qreal y = std::fmod(point.y() + scroll_, row);
    if (clip.id != selected_ || y < row - 17 || y > row - 4) return std::nullopt;
    std::optional<std::size_t> nearest;
    qreal reach = 6;
    const auto all = moments(clip);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const std::int64_t frame = frameOf(*editor_->sequence(), clip, all[i]);
        if (frame < clip.frames.start || frame >= clip.frames.end) continue; // cut off
        const qreal far = std::abs((static_cast<qreal>(frame) + .5 - origin_) * zoom_ - point.x());
        if (far < reach) {
            reach = far;
            nearest = i;
        }
    }
    return nearest;
}

std::int64_t Timeline::movable(const Clip& clip, std::int64_t delta) const {
    const auto all = moments(clip);
    if (point_ >= all.size()) return 0;
    const auto frame = [&](std::size_t i) { return frameOf(*editor_->sequence(), clip, all[i]); };
    std::int64_t low = clip.frames.start, high = clip.frames.end - 1;
    // Later in a clip that plays backwards is earlier in its file.
    const bool before = point_ > 0, after = point_ + 1 < all.size();
    if (clip.reversed ? after : before) low = std::max(low, frame(clip.reversed ? point_ + 1 : point_ - 1) + 1);
    if (clip.reversed ? before : after) high = std::min(high, frame(clip.reversed ? point_ - 1 : point_ + 1) - 1);
    const std::int64_t now = frame(point_);
    return low > high ? 0 : std::clamp(now + delta, low, high) - now;
}

void Timeline::movePoint(std::int64_t delta) {
    const auto current = chosen();
    if (!current || point_ >= moments(current->clip).size()) return;
    const Clip& clip = current->clip;
    // From one frame to the other, whatever the speeds between them are.
    const std::int64_t length = clip.frames.end - clip.frames.start;
    const auto into = [&](std::int64_t frame) { return sourceSpan(*editor_->sequence(), clip, clip.reversed ? length - (frame - clip.frames.start) : frame - clip.frames.start); };
    const std::int64_t here = frameOf(*editor_->sequence(), clip, moments(clip)[point_]);
    const Rational by = into(here + delta) - into(here);
    if (clip.path.empty()) {
        auto line = clip.levels.line;
        line[point_].at = line[point_].at + by;
        vary(std::move(line));
        return;
    }
    std::vector<Pose> path = clip.path;
    path[point_].at = path[point_].at + by;
    if (clip.cover) editor_->apply(CoverClip{selected_, clip.placement, clip.cover, path});
    else editor_->apply(PlaceClip{selected_, clip.placement, {}, path});
}

std::int64_t Timeline::fadable(const Clip& clip, std::int64_t delta) const {
    const Levels& levels = clip.levels;
    const std::int64_t length = clip.frames.end - clip.frames.start;
    if (edge_ == Edge::FadeIn) return std::clamp(delta, -levels.fadeIn, length - levels.fadeOut - levels.fadeIn);
    return std::clamp(delta, std::max(levels.fadeIn, levels.crossfade) + levels.fadeOut - length, levels.fadeOut);
}

std::int64_t Timeline::trimmable(const Hit& target, std::int64_t delta, Edge edge, bool roll) const {
    const auto sequence = editor_->sequence();
    const Clip& clip = target.clip;
    const auto& clips = sequence->tracks[target.track]->clips;
    const auto self = std::find_if(clips.begin(), clips.end(), [&](const Clip& c) { return c.id == clip.id; });
    const std::int64_t length = clip.frames.end - clip.frames.start;
    const Asset& asset = sequence->assets.at(clip.asset);
    try {
        const Rational before = clip.sourceIn - asset.start, after = asset.end - clip.sourceIn - sourceSpan(*sequence, clip, length);
        if (edge == Edge::Head) {
            const std::int64_t room = clip.frames.start - (roll || self == clips.begin() ? 0 : std::prev(self)->frames.end);
            return std::clamp(delta, -std::min(room, longer(*sequence, clip, false, clip.reversed ? after : before)), length - 1);
        }
        std::int64_t room = longer(*sequence, clip, true, clip.reversed ? before : after);
        if (!roll && std::next(self) != clips.end()) room = std::min(room, std::next(self)->frames.start - clip.frames.end);
        return std::clamp(delta, 1 - length, room);
    } catch (const std::overflow_error&) {
        return 0;
    }
}

std::int64_t Timeline::trimmableTogether(std::int64_t delta) const {
    const auto sequence = editor_->sequence();
    for (std::size_t t = 0; t < sequence->tracks.size(); ++t)
        for (const auto& clip : sequence->tracks[t]->clips)
            if (linked(clip)) delta = trimmable({t, clip}, delta, edge_);
    return delta;
}

std::optional<Timeline::Cut> Timeline::cutAt(const Hit& target, Edge edge) const {
    const auto& clips = editor_->sequence()->tracks[target.track]->clips;
    const auto self = std::ranges::find_if(clips, [&](const Clip& c) { return c.id == target.clip.id; });
    if (self == clips.end() || (edge == Edge::Head ? self == clips.begin() : std::next(self) == clips.end())) return std::nullopt;
    const Clip &left = edge == Edge::Head ? *std::prev(self) : *self, &right = edge == Edge::Head ? *self : *std::next(self);
    if (left.frames.end != right.frames.start) return std::nullopt;
    return Cut{left.id, right.id, left.link, right.link, right.frames.start};
}

std::int64_t Timeline::rollable(const Cut& cut, std::int64_t delta) const {
    const auto sequence = editor_->sequence();
    for (std::size_t t = 0; t < sequence->tracks.size(); ++t)
        for (const auto& clip : sequence->tracks[t]->clips) {
            if (cut.before(clip)) delta = trimmable({t, clip}, delta, Edge::Tail, true);
            else if (cut.after(clip)) delta = trimmable({t, clip}, delta, Edge::Head, true);
        }
    return delta;
}

namespace {

// A picture that stands still changes to the next one.
Rational slipSpeed(const Clip& clip) { return held(clip) ? Rational{1} : clip.speed; }

} // namespace

std::int64_t Timeline::slippable(std::int64_t frames) const {
    const auto current = chosen();
    if (!current) return 0;
    const auto sequence = editor_->sequence();
    const Clip& named = current->clip;
    // Later in a clip that plays backwards is earlier in its file.
    if (named.reversed) frames = -frames;
    try {
        for (const auto& track : sequence->tracks)
            for (const auto& clip : track->clips) {
                if (!linked(clip)) continue;
                const Asset& asset = sequence->assets.at(clip.asset);
                const auto room = [&](const Rational& seconds) { return floor(seconds * sequence->rate / slipSpeed(named)); };
                frames = std::clamp(frames, -room(clip.sourceIn - asset.start),
                                    room(asset.end - clip.sourceIn - sourceSpan(*sequence, clip, clip.frames.end - clip.frames.start)));
            }
    } catch (const std::overflow_error&) {
        return 0;
    }
    return named.reversed ? -frames : frames;
}

void Timeline::slipSelected(qint64 frames) {
    const auto current = chosen();
    if (!current || grabbed_) return;
    const Clip& clip = current->clip;
    if (!clip.text.content.empty() || clip.cover) return editor_->tell(tr("This clip has no file"));
    frames = slippable(frames);
    if (!frames) return editor_->tell(tr("The file has nothing more on this side"));
    editor_->apply(SlipClip{selected_, Rational{clip.reversed ? -frames : frames} * slipSpeed(clip) / editor_->sequence()->rate});
}

void Timeline::slideSelected(qint64 frames) {
    const auto current = chosen();
    if (!current || grabbed_) return;
    const auto head = cutAt(*current, Edge::Head), tail = cutAt(*current, Edge::Tail);
    if (!head || !tail) return editor_->tell(tr("A clip has to touch this one on both sides"));
    const auto sequence = editor_->sequence();
    for (std::size_t t = 0; t < sequence->tracks.size(); ++t)
        for (const auto& clip : sequence->tracks[t]->clips) {
            if (head->before(clip)) frames = trimmable({t, clip}, frames, Edge::Tail, true);
            if (tail->after(clip)) frames = trimmable({t, clip}, frames, Edge::Head, true);
        }
    if (!frames) return editor_->tell(tr("The clips beside it have nothing more to give"));
    editor_->apply(SlideClip{selected_, frames});
}

void Timeline::rollToPlayhead() {
    const auto current = chosen();
    if (!current || grabbed_) return;
    auto cut = cutAt(*current, Edge::Head);
    if (const auto end = cutAt(*current, Edge::Tail); end && (!cut || std::abs(playhead_ - end->frame) < std::abs(playhead_ - cut->frame))) cut = end;
    if (!cut) return editor_->tell(tr("No other clip touches this one"));
    if (const std::int64_t delta = rollable(*cut, playhead_ - cut->frame)) editor_->apply(RollTail{cut->left, delta});
}

std::int64_t Timeline::snap(std::int64_t delta) {
    const auto sequence = editor_->sequence();
    const auto moves = [&](const Clip& clip) { return cut_ ? cut_->before(clip) || cut_->after(clip) : edge_ == Edge::None ? follows(clip) : linked(clip); };
    std::vector<std::int64_t> moving; // edges, where the drag puts them
    if (cut_) moving.push_back(cut_->frame + delta);
    else for (const auto& track : sequence->tracks)
        for (const auto& clip : track->clips)
            if (moves(clip)) {
                if (edge_ != Edge::Tail) moving.push_back(clip.frames.start + delta);
                if (edge_ != Edge::Head) moving.push_back(clip.frames.end + delta);
            }
    std::optional<std::int64_t> best;
    snapped_.reset();
    const auto offer = [&](std::int64_t frame) {
        for (const std::int64_t edge : moving) {
            const std::int64_t step = frame - edge;
            if (static_cast<qreal>(std::abs(step)) * zoom_ > pull || (best && std::abs(step) >= std::abs(*best))) continue;
            best = step;
            snapped_ = frame;
        }
    };
    offer(0);
    offer(playhead_);
    for (const std::int64_t mark : {markIn_, markOut_})
        if (mark >= 0) offer(mark);
    for (const auto& [frame, name] : sequence->markers) offer(frame);
    for (const auto& track : sequence->tracks)
        for (const auto& clip : track->clips)
            if (!moves(clip)) {
                offer(clip.frames.start);
                offer(clip.frames.end);
            }
    return delta + best.value_or(0);
}

std::optional<Timeline::Hit> Timeline::chosen() const {
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr; sequence && selected_)
        for (std::size_t t = 0; t < sequence->tracks.size(); ++t)
            for (const auto& clip : sequence->tracks[t]->clips)
                if (clip.id == selected_) return Hit{t, clip};
    return std::nullopt;
}

// Another track of the same kind under the pointer.
std::optional<std::size_t> Timeline::dropTrack(qreal y) const {
    const auto current = chosen();
    if (!current || slip_ || !others_.empty()) return std::nullopt; // several stay on their tracks
    const auto sequence = editor_->sequence();
    const auto line = static_cast<std::size_t>(std::clamp((y + scroll_) / row, 0., static_cast<qreal>(sequence->tracks.size() - 1)));
    const std::size_t track = lines(*sequence)[line];
    if (track == current->track || sequence->tracks[track]->kind != sequence->tracks[current->track]->kind) return std::nullopt;
    return track;
}

bool Timeline::onSelected() const {
    const auto current = chosen();
    return current && playhead_ >= current->clip.frames.start && playhead_ < current->clip.frames.end;
}

std::optional<Clip> Timeline::look() const {
    const auto current = chosen();
    if (!current) return std::nullopt;
    const Range& frames = current->clip.frames;
    return posed(*editor_->sequence(), current->clip, std::clamp(playhead_, frames.start, frames.end - 1));
}

bool Timeline::shape(const Placement& placement, const Cover& cover) {
    const auto current = chosen();
    if (!current) return false;
    const Clip& clip = current->clip;
    std::vector<Pose> path;
    if (!clip.path.empty()) {
        if (!onSelected()) {
            editor_->tell(tr("Move the playhead onto the clip first. A change of a moving clip belongs to one moment"));
            Q_EMIT selectionChanged(); // the field shows what is stored
            return false;
        }
        path = withPose(*editor_->sequence(), clip, playhead_, placement, cover);
    }
    if (clip.cover) return bool(editor_->apply(CoverClip{selected_, placement, cover, path}));
    return bool(editor_->apply(PlaceClip{selected_, placement, {}, path}));
}

QVariantMap Timeline::path() const {
    const auto current = chosen();
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!current || sequence->tracks[current->track]->kind != TrackKind::Video) return {};
    const Clip& clip = current->clip;
    const bool here = onSelected() && withoutPose(*sequence, clip, playhead_).size() != clip.path.size();
    return {{QStringLiteral("points"), static_cast<int>(clip.path.size())}, {QStringLiteral("here"), here}, {QStringLiteral("smooth"), clip.smooth}, {QStringLiteral("inside"), onSelected()}};
}

void Timeline::setMoving(bool moving) {
    const auto current = chosen();
    const auto now = look();
    if (current && moving == current->clip.path.empty() && onSelected()) {
        const std::vector<Pose> path = moving ? withPose(*editor_->sequence(), current->clip, playhead_, now->placement, now->cover) : std::vector<Pose>{};
        if (now->cover) editor_->apply(CoverClip{selected_, now->placement, now->cover, path});
        else editor_->apply(PlaceClip{selected_, now->placement, {}, path});
    }
    Q_EMIT selectionChanged(); // the box shows what is stored
}

QVariantMap Timeline::line() const {
    const auto current = chosen();
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!current || sequence->tracks[current->track]->kind != TrackKind::Audio) return {};
    const auto points = current->clip.levels.line.size();
    const bool here = onSelected() && withoutVolume(*sequence, current->clip, playhead_).size() != points;
    return {{QStringLiteral("points"), static_cast<int>(points)}, {QStringLiteral("here"), here}, {QStringLiteral("inside"), onSelected()}};
}

bool Timeline::vary(std::vector<VolumePoint> line) {
    const auto current = chosen();
    if (!current) return false;
    Levels levels = current->clip.levels;
    levels.line = std::move(line);
    return bool(editor_->apply(PlaceClip{selected_, current->clip.placement, levels, current->clip.path}));
}

void Timeline::setVarying(bool varying) {
    const auto current = chosen();
    if (current && varying == current->clip.levels.line.empty() && onSelected())
        vary(varying ? withVolume(*editor_->sequence(), current->clip, playhead_, Rational{1}) : std::vector<VolumePoint>{});
    Q_EMIT selectionChanged(); // the box shows what is stored
}

void Timeline::removePoint() {
    const auto current = chosen();
    if (!current || !onSelected()) return;
    if (!current->clip.levels.line.empty()) {
        auto line = withoutVolume(*editor_->sequence(), current->clip, playhead_);
        if (line.size() != current->clip.levels.line.size()) vary(std::move(line));
        return;
    }
    const std::vector<Pose> path = withoutPose(*editor_->sequence(), current->clip, playhead_);
    if (path.size() == current->clip.path.size()) return;
    if (path.empty()) return setMoving(false);
    if (current->clip.cover) editor_->apply(CoverClip{selected_, current->clip.placement, current->clip.cover, path});
    else editor_->apply(PlaceClip{selected_, current->clip.placement, {}, path});
}

void Timeline::setSmooth(bool smooth) {
    if (const auto current = chosen(); current && !current->clip.path.empty()) editor_->apply(SmoothClip{selected_, smooth});
    Q_EMIT selectionChanged(); // the box shows what is stored
}

void Timeline::goToPoint(int direction) {
    const auto current = chosen();
    if (!current) return;
    std::optional<std::int64_t> nearest;
    for (const Rational& moment : moments(current->clip)) {
        const std::int64_t frame = frameOf(*editor_->sequence(), current->clip, moment);
        if (frame < current->clip.frames.start || frame >= current->clip.frames.end) continue; // cut off
        if (direction < 0 ? frame < playhead_ && (!nearest || frame > *nearest) : frame > playhead_ && (!nearest || frame < *nearest)) nearest = frame;
    }
    if (nearest) goTo(*nearest);
}

QVariantMap Timeline::placement() const {
    QVariantMap values;
    const auto current = look();
    if (!current || editor_->sequence()->tracks[chosen()->track]->kind != TrackKind::Video) return values;
    for (const auto& [name, field] : fields) {
        if (current->cover && field != &Placement::x && field != &Placement::y && field != &Placement::opacity) continue;
        const Rational& value = current->placement.*field;
        values.insert(QLatin1String(name), 100. * static_cast<double>(value.num()) / static_cast<double>(value.den()));
    }
    if (!current->cover) values.insert(QStringLiteral("turn"), real(current->placement.turn)); // in degrees
    return values;
}

void Timeline::place(const QString& name, double percent) {
    const auto current = look();
    if (!current || !(std::abs(percent) <= 1e6)) return;
    if (name == QStringLiteral("turn")) {
        Placement placement = current->placement;
        placement.turn = Rational(std::llround(std::clamp(percent, -3600., 3600.) * 10), 10);
        if (placement != current->placement && !current->cover) shape(placement, current->cover);
    }
    for (const auto& [known, field] : fields)
        if (name == QLatin1String(known)) {
            Placement placement = current->placement;
            placement.*field = Rational(std::llround(percent * 10), 1000);
            if (placement != current->placement) shape(placement, current->cover);
        }
}

void Timeline::placeAt(double x, double y, double scale) {
    const auto current = look();
    if (!current || !(std::abs(x) <= 1e6 && std::abs(y) <= 1e6 && std::abs(scale) <= 1e6)) return;
    Placement placement = current->placement;
    // A value that the mouse did not change keeps its exact fraction.
    const auto set = [](Rational& value, double percent) {
        const Rational rounded(std::llround(percent * 10), 1000);
        if (std::abs(100. * static_cast<double>(value.num()) / static_cast<double>(value.den()) - percent) > 1e-6) value = rounded;
    };
    set(placement.x, x);
    set(placement.y, y);
    set(placement.scale, scale);
    if (placement != current->placement) shape(placement, current->cover);
}

QVariantMap Timeline::levels() const {
    QVariantMap values;
    const auto current = chosen();
    if (!current) return values;
    const Levels& levels = current->clip.levels;
    if (editor_->sequence()->tracks[current->track]->kind == TrackKind::Audio) {
        values.insert(QStringLiteral("volume"), 100. * static_cast<double>(levels.volume.num()) / static_cast<double>(levels.volume.den()));
        if (!levels.line.empty()) {
            const Range& frames = current->clip.frames;
            const auto frame = std::clamp(playhead_, frames.start, frames.end - 1) - frames.start;
            values.insert(QStringLiteral("here"), 100. * along(volumeLine(current->clip), sourceAt(*editor_->sequence(), current->clip, static_cast<double>(frame) + .5)));
        }
        values.insert(QStringLiteral("balance"), 100. * static_cast<double>(levels.balance.num()) / static_cast<double>(levels.balance.den()));
        values.insert(QStringLiteral("under"), static_cast<double>(levels.under));
        values.insert(QStringLiteral("lowCut"), static_cast<double>(levels.lowCut));
        values.insert(QStringLiteral("denoise"), static_cast<double>(levels.denoise));
        values.insert(QStringLiteral("bass"), static_cast<double>(levels.tone.bass));
        values.insert(QStringLiteral("clarity"), static_cast<double>(levels.tone.clarity));
        values.insert(QStringLiteral("treble"), static_cast<double>(levels.tone.treble));
        const Space& space = levels.space;
        values.insert(QStringLiteral("room"), space == Space{} ? 0 : 1 + static_cast<int>(space.room));
        if (space != Space{}) values.insert(QStringLiteral("space"), static_cast<double>(space.amount));
        values.insert(QStringLiteral("even"), 100. * static_cast<double>(levels.even.num()) / static_cast<double>(levels.even.den()));
    }
    if (const auto measured = takesLoudness(); measured && levels.volume > Rational{0})
        values.insert(QStringLiteral("loudness"), *measured + 20 * std::log10(static_cast<double>(levels.volume.num()) / static_cast<double>(levels.volume.den())));
    const Rational& speed = current->clip.speed;
    if (held(current->clip)) values.insert(QStringLiteral("held"), static_cast<double>(current->clip.frames.end - current->clip.frames.start) / framesPerSecond());
    else {
        values.insert(QStringLiteral("speed"), 100 * real(speed));
        values.insert(QStringLiteral("endSpeed"), 100 * real(endSpeed(current->clip)));
    }
    if (values.contains(QStringLiteral("volume")) && (speed != Rational{1} || current->clip.ramp != Rational{0})) values.insert(QStringLiteral("keepPitch"), levels.keepPitch);
    if (!held(current->clip)) values.insert(QStringLiteral("reversed"), current->clip.reversed);
    values.insert(QStringLiteral("fadeIn"), static_cast<double>(levels.fadeIn) / framesPerSecond());
    values.insert(QStringLiteral("crossfade"), static_cast<double>(levels.crossfade) / framesPerSecond());
    values.insert(QStringLiteral("fadeOut"), static_cast<double>(levels.fadeOut) / framesPerSecond());
    return values;
}

std::int64_t Timeline::shownCrossfade(std::size_t track, const Clip& clip) const {
    const auto sequence = editor_->sequence();
    const auto& clips = sequence->tracks[track]->clips;
    const auto found = std::partition_point(clips.begin(), clips.end(), [&](const Clip& c) { return c.frames.end < clip.frames.start; });
    const Clip* before = found == clips.end() ? nullptr : &*found;
    try {
        return crossfade(*sequence, before, clip);
    } catch (const std::overflow_error&) {
        return 0;
    }
}

namespace {

constexpr std::array<std::pair<const char*, Rational Grade::*>, 8> shades{{
    {"brightness", &Grade::brightness}, {"contrast", &Grade::contrast}, {"saturation", &Grade::saturation}, {"warmth", &Grade::warmth},
    {"noGreen", &Grade::noGreen}, {"noBlue", &Grade::noBlue}, {"shadows", &Grade::shadows}, {"highlights", &Grade::highlights}}};

} // namespace

QVariantMap Timeline::grade() const {
    QVariantMap values;
    const auto current = chosen();
    if (!current || editor_->sequence()->tracks[current->track]->kind != TrackKind::Video || current->clip.cover || !current->clip.text.content.empty()) return values;
    for (const auto& [name, field] : shades) {
        const Rational& value = current->clip.grade.*field;
        values.insert(QLatin1String(name), 100. * static_cast<double>(value.num()) / static_cast<double>(value.den()));
    }
    return values;
}

void Timeline::setGrade(const QString& name, double percent) {
    if (grade().isEmpty() || !(std::abs(percent) <= 100)) return;
    const auto current = chosen();
    Grade wanted = current->clip.grade;
    for (const auto& [known, field] : shades)
        if (name == QLatin1String(known)) wanted.*field = Rational(std::llround(percent * 10), 1000);
    color(wanted);
}

QVariantList Timeline::curves() const {
    if (grade().isEmpty()) return {};
    QVariantList all;
    const Grade now = chosen()->clip.grade;
    for (const auto& curve : now.curves) {
        QVariantList points;
        for (const CurvePoint& point : curve) points.push_back(curvePoint(point));
        all.push_back(QVariant(points)); // as one entry
    }
    return all;
}

void Timeline::setCurve(int which, const QVariantList& points, bool first) {
    if (grade().isEmpty() || which < 0 || which > 3) return;
    std::vector<CurvePoint> curve;
    for (const QVariant& point : points) curve.push_back(curvePoint(point.toPointF()));
    if (curve == std::vector<CurvePoint>{{Rational{0}, Rational{0}}, {Rational{1}, Rational{1}}}) curve.clear();
    step(first, [&] {
        Grade wanted = chosen()->clip.grade;
        wanted.curves[static_cast<std::size_t>(which)] = curve;
        color(wanted);
    });
}

void Timeline::color(const Grade& wanted) {
    const auto current = chosen();
    // The whole recording, because cuts leave many parts of it.
    std::vector<ClipId> ids;
    bool same = true;
    for (const Clip& clip : editor_->sequence()->tracks[current->track]->clips) {
        if (clip.asset != current->clip.asset || clip.cover || !clip.text.content.empty()) continue;
        ids.push_back(clip.id);
        same = same && clip.grade == wanted;
    }
    if (same || !editor_->apply(SetGrade{ids, wanted})) Q_EMIT selectionChanged(); // shows what is stored
}

QVariantMap Timeline::cube() const {
    if (grade().isEmpty()) return {}; // no picture from a file
    const Look look = chosen()->clip.look;
    return {{QStringLiteral("name"), QString::fromStdString(look.file)}, {QStringLiteral("strength"), 100 * real(look.strength)}};
}

void Timeline::addLook(const QUrl& file) {
    if (grade().isEmpty()) return;
    const auto name = editor_->addLook(file);
    if (name) wear({*name, Rational{1}});
}

void Timeline::setLook(double percent) {
    if (grade().isEmpty() || !(percent >= 0 && percent <= 100)) return;
    const Look now = chosen()->clip.look;
    const Rational strength(std::llround(percent * 10), 1000);
    if (now != Look{}) wear(strength == Rational{0} ? Look{} : Look{now.file, strength});
}

void Timeline::wear(const Look& look) {
    const auto current = chosen();
    std::vector<ClipId> ids;
    bool same = true;
    for (const Clip& clip : editor_->sequence()->tracks[current->track]->clips) { // as for the grade
        if (clip.asset != current->clip.asset || clip.cover || !clip.text.content.empty()) continue;
        ids.push_back(clip.id);
        same = same && clip.look == look;
    }
    if (same || !editor_->apply(SetLook{ids, look})) Q_EMIT selectionChanged(); // shows what is stored
}

int Timeline::crossing() const {
    const auto current = chosen();
    if (!current || !current->clip.levels.crossfade || editor_->sequence()->tracks[current->track]->kind != TrackKind::Video) return -1;
    return static_cast<int>(current->clip.crossing);
}

void Timeline::setCrossing(int crossing) {
    if (this->crossing() < 0) return;
    if (crossing == this->crossing() || !editor_->apply(SetCrossing{selected_, static_cast<Crossing>(crossing)})) Q_EMIT selectionChanged(); // shows what is stored
}

int Timeline::blend() const {
    const auto current = chosen();
    if (!current || editor_->sequence()->tracks[current->track]->kind != TrackKind::Video || current->clip.cover) return -1;
    return static_cast<int>(current->clip.blend);
}

// The selected clip, and for a picture from a file the whole recording on its track.
std::vector<Clip> Timeline::recording() const {
    const auto current = chosen();
    std::vector<Clip> clips{current->clip};
    if (current->clip.text.content.empty())
        for (const Clip& clip : editor_->sequence()->tracks[current->track]->clips)
            if (clip.id != current->clip.id && clip.asset == current->clip.asset && !clip.cover && clip.text.content.empty()) clips.push_back(clip);
    return clips;
}

void Timeline::setBlend(int blend) {
    if (this->blend() < 0) return;
    const auto wanted = static_cast<Blend>(blend);
    std::vector<ClipId> ids;
    bool same = true;
    for (const Clip& clip : recording()) {
        ids.push_back(clip.id);
        same = same && clip.blend == wanted;
    }
    if (same || !editor_->apply(SetBlend{ids, wanted})) Q_EMIT selectionChanged(); // shows what is stored
}

QVariantMap Timeline::edge() const {
    if (mirrored() < 0) return {};
    const librestory::Edge edge = chosen()->clip.edge;
    return {{QStringLiteral("round"), 100 * real(edge.round)}, {QStringLiteral("border"), 100 * real(edge.border)}, {QStringLiteral("borderColor"), QColor::fromRgb(edge.color).name()}};
}

void Timeline::setEdge(const QString& field, const QVariant& value) {
    if (mirrored() < 0) return;
    librestory::Edge wanted = chosen()->clip.edge;
    const auto part = [&](double most) { return Rational(std::llround(std::clamp(value.toDouble(), 0., most) * 10), 1000); };
    if (field == QStringLiteral("round")) wanted.round = part(100);
    else if (field == QStringLiteral("border")) wanted.border = part(50);
    else if (field == QStringLiteral("borderColor")) wanted.color = QColor(value.toString()).rgb() & 0xffffff;
    std::vector<ClipId> ids;
    bool same = true;
    for (const Clip& clip : recording()) {
        ids.push_back(clip.id);
        same = same && clip.edge == wanted;
    }
    if (same || !editor_->apply(SetEdge{ids, wanted})) Q_EMIT selectionChanged(); // shows what is stored
}

void Timeline::square(double width, double height) {
    const auto current = look();
    if (!current || width <= 0 || height <= 0) return;
    Placement placement = current->placement;
    const double wide = width * (1 - real(placement.left) - real(placement.right)), tall = height * (1 - real(placement.top) - real(placement.bottom));
    const auto hide = [](Rational& one, Rational& other, double more) {
        for (Rational* side : {&one, &other}) *side = Rational(std::llround((real(*side) + more / 2) * 10000), 10000);
    };
    if (wide > tall) hide(placement.left, placement.right, (wide - tall) / width);
    else hide(placement.top, placement.bottom, (tall - wide) / height);
    if (placement != current->placement) shape(placement, current->cover);
}

int Timeline::mirrored() const {
    return blend() < 0 || !chosen()->clip.text.content.empty() ? -1 : chosen()->clip.mirrored;
}

void Timeline::setMirrored(int mirrored) {
    if (this->mirrored() < 0) return;
    std::vector<ClipId> ids;
    for (const Clip& clip : recording())
        if (clip.mirrored != (mirrored > 0)) ids.push_back(clip.id);
    if (ids.empty() || !editor_->apply(MirrorClips{ids, mirrored > 0})) Q_EMIT selectionChanged(); // shows what is stored
}

std::vector<ClipId> Timeline::takes() const {
    std::vector<ClipId> ids;
    const auto current = chosen();
    if (!current || editor_->sequence()->tracks[current->track]->kind != TrackKind::Audio) return ids;
    for (const Clip& clip : editor_->sequence()->tracks[current->track]->clips)
        if (clip.asset == current->clip.asset) ids.push_back(clip.id);
    return ids;
}

std::optional<double> Timeline::takesLoudness(bool leveled) const {
    const auto ids = takes();
    if (ids.empty()) return std::nullopt;
    const auto current = chosen();
    const auto found = shapes_.find(current->clip.asset);
    if (found == shapes_.end() || !found->second || !found->second->whole()) return std::nullopt;
    const Waveforms::Shape& shape = *found->second;
    const auto sequence = editor_->sequence();
    std::vector<double> tenths;
    std::map<std::pair<double, double>, std::vector<double>> factors; // of the parts with one setting
    for (const Clip& clip : sequence->tracks[current->track]->clips) {
        if (clip.asset != current->clip.asset) continue;
        // The tenths whose middle is inside the clip.
        const double start = real(clip.sourceIn), end = start + real(sourceSpan(*sequence, clip, clip.frames.end - clip.frames.start));
        const auto place = [&](double seconds) {
            return static_cast<std::size_t>(std::clamp(std::ceil(seconds * 10 - .5) - static_cast<double>(shape.firstTenth), 0., static_cast<double>(shape.tenths.size())));
        };
        const double balance = real(clip.levels.balance), left = std::min(1., 1 - balance), right = std::min(1., 1 + balance);
        const std::vector<double>* factor = nullptr;
        if (leveled && clip.levels.even != Rational{0}) {
            const auto [known, added] = factors.try_emplace({real(clip.levels.even), real(clip.levels.usual)});
            if (added) {
                std::vector<double> both;
                for (const auto& [l, r] : shape.tenths) both.push_back(static_cast<double>(l) + static_cast<double>(r));
                known->second = leveledTenths(both, real(clip.levels.even), real(clip.levels.usual));
                for (std::size_t i = 0; i < both.size(); ++i) known->second[i] = both[i] > 0 ? known->second[i] / both[i] : 1;
            }
            factor = &known->second;
        }
        for (std::size_t i = place(start), last = place(end); i < last; ++i)
            tenths.push_back((left * left * shape.tenths[i].first + right * right * shape.tenths[i].second) * (factor ? (*factor)[i] : 1));
    }
    return integratedLoudness(tenths);
}

void Timeline::setLoudness(double target) {
    const auto ids = takes();
    if (ids.empty() || !(target >= -70 && target <= 0)) return;
    const auto shape = shapes_.find(chosen()->clip.asset);
    const auto measured = takesLoudness();
    if (!measured) {
        const bool reading = shape == shapes_.end() || !shape->second || !shape->second->whole();
        editor_->tell(reading ? tr("The sound is still being read") : tr("This sound is silent"));
        return;
    }
    const double wanted = std::pow(10, (target - *measured) / 20);
    const Rational volume(std::llround(std::min(10., wanted) * 1000), 1000);
    const auto sequence = editor_->sequence();
    const auto& clips = sequence->tracks[chosen()->track]->clips;
    if (std::ranges::all_of(clips, [&](const Clip& clip) { return clip.asset != chosen()->clip.asset || clip.levels.volume == volume; }))
        editor_->tell(tr("This sound already has that loudness"));
    else if (editor_->apply(SetVolume{ids, volume}))
        editor_->tell(wanted > 10 ? tr("The volume is at its limit of 1000 %. This recording is too quiet for more")
                                  : tr("Volume of %n part(s) set to %1 %", nullptr, static_cast<int>(ids.size())).arg(100. * static_cast<double>(volume.num()) / static_cast<double>(volume.den()), 0, 'f', 1));
}

void Timeline::setLevel(const QString& name, double value) {
    static const std::map<QString, std::int64_t Tone::*> parts{{QStringLiteral("bass"), &Tone::bass}, {QStringLiteral("clarity"), &Tone::clarity}, {QStringLiteral("treble"), &Tone::treble}};
    const auto part = parts.find(name);
    const auto current = chosen();
    if (!current || !(value >= (name == QStringLiteral("balance") || part != parts.end() ? -100 : 0) && value <= 1e6)) return;
    const Clip& clip = current->clip;
    if (name == QStringLiteral("speed")) {
        const Rational speed(std::llround(value * 10), 1000);
        const auto pitch = clip.speed == Rational{1} && clip.ramp == Rational{0} ? std::optional(true) : std::nullopt;
        // The start of a ramp, which goes on to the same speed as before.
        if (speed == clip.speed || !(clip.ramp == Rational{0} ? editor_->apply(SpeedClip{selected_, speed, clip.reversed, pitch}) : ramp(speed, endSpeed(clip), pitch))) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("endSpeed")) {
        const Rational speed(std::llround(value * 10), 1000);
        const auto pitch = clip.speed == Rational{1} && clip.ramp == Rational{0} ? std::optional(true) : std::nullopt;
        if (speed == endSpeed(clip) || !ramp(clip.speed, speed, pitch)) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("held")) {
        const std::int64_t length = std::max<std::int64_t>(1, std::llround(value * framesPerSecond()));
        if (length == clip.frames.end - clip.frames.start || !editor_->apply(HoldClip{selected_, length})) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("lowCut")) {
        // The whole recording, because silences cut it into many parts.
        const std::int64_t hz = value < .5 ? 0 : std::clamp<std::int64_t>(std::llround(value), 10, 500);
        const auto ids = takes();
        const auto& all = editor_->sequence()->tracks[current->track]->clips;
        if (ids.empty() || std::ranges::all_of(all, [&](const Clip& c) { return c.asset != clip.asset || c.levels.lowCut == hz; }) || !editor_->apply(SetLowCut{ids, hz})) Q_EMIT selectionChanged();
        return;
    }
    if (part != parts.end()) {
        Tone tone = clip.levels.tone;
        tone.*part->second = std::clamp<std::int64_t>(std::llround(value), -12, 12);
        const auto ids = takes();
        const auto& all = editor_->sequence()->tracks[current->track]->clips;
        if (ids.empty() || std::ranges::all_of(all, [&](const Clip& c) { return c.asset != clip.asset || c.levels.tone == tone; }) || !editor_->apply(SetTone{ids, tone})) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("room") || name == QStringLiteral("space")) {
        Space space = clip.levels.space;
        if (name == QStringLiteral("space")) space.amount = std::clamp<std::int64_t>(std::llround(value), 1, 100);
        else if (const auto room = std::clamp<std::int64_t>(std::llround(value), 0, 3); room == 0) space = {};
        else space = {static_cast<Room>(room - 1), space.amount ? space.amount : 30};
        const auto ids = takes();
        const auto& all = editor_->sequence()->tracks[current->track]->clips;
        if (ids.empty() || std::ranges::all_of(all, [&](const Clip& c) { return c.asset != clip.asset || c.levels.space == space; }) || !editor_->apply(SetSpace{ids, space})) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("denoise")) {
        const std::int64_t decibels = std::clamp<std::int64_t>(std::llround(value), 0, 40);
        const auto ids = takes();
        const auto& all = editor_->sequence()->tracks[current->track]->clips;
        if (ids.empty() || std::ranges::all_of(all, [&](const Clip& c) { return c.asset != clip.asset || c.levels.denoise == decibels; }) || !editor_->apply(SetDenoise{ids, decibels})) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("under")) {
        const std::int64_t decibels = std::clamp<std::int64_t>(std::llround(value), 0, 40);
        const auto ids = takes();
        const auto& all = editor_->sequence()->tracks[current->track]->clips;
        if (ids.empty() || std::ranges::all_of(all, [&](const Clip& c) { return c.asset != clip.asset || c.levels.under == decibels; }) || !editor_->apply(SetUnder{ids, decibels})) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("even")) {
        const Rational even(std::clamp<std::int64_t>(std::llround(value * 10), 0, 1000), 1000);
        // Measured once, so that later cuts do not change the sound of the rest.
        Rational usual = clip.levels.usual;
        if (even == Rational{0}) usual = Rational{0};
        else if (clip.levels.even == Rational{0}) {
            const auto measured = takesLoudness(false);
            if (!measured) {
                const auto shape = shapes_.find(clip.asset);
                editor_->tell(shape == shapes_.end() || !shape->second || !shape->second->whole() ? tr("The sound is still being read") : tr("This sound is silent"));
                Q_EMIT selectionChanged();
                return;
            }
            usual = Rational(std::clamp<std::int64_t>(std::llround(*measured * 10), -700, 0), 10);
        }
        const auto ids = takes();
        const auto& all = editor_->sequence()->tracks[current->track]->clips;
        if (ids.empty() || std::ranges::all_of(all, [&](const Clip& c) { return c.asset != clip.asset || (c.levels.even == even && c.levels.usual == usual); }) || !editor_->apply(SetEven{ids, even, usual})) Q_EMIT selectionChanged();
        return;
    }
    if (name == QStringLiteral("here")) {
        if (!onSelected()) {
            editor_->tell(tr("Move the playhead onto the clip first. This volume belongs to one moment"));
            Q_EMIT selectionChanged(); // the field shows what is stored
        } else vary(withVolume(*editor_->sequence(), clip, playhead_, Rational(std::llround(value * 10), 1000)));
        return;
    }
    Levels levels = clip.levels;
    const std::int64_t length = clip.frames.end - clip.frames.start;
    const auto frames = static_cast<std::int64_t>(std::llround(value * framesPerSecond()));
    if (name == QStringLiteral("volume")) levels.volume = Rational(std::llround(value * 10), 1000);
    else if (name == QStringLiteral("balance")) levels.balance = Rational(std::llround(value * 10), 1000);
    else if (name == QStringLiteral("fadeIn")) {
        levels.fadeIn = std::min(frames, length - levels.fadeOut);
        if (levels.fadeIn) levels.crossfade = 0;
    } else if (name == QStringLiteral("fadeOut")) levels.fadeOut = std::min(frames, length - std::max(levels.fadeIn, levels.crossfade));
    else if (name == QStringLiteral("crossfade")) {
        levels.crossfade = std::min(frames, length - levels.fadeOut);
        Clip wanted = clip;
        wanted.levels = levels;
        levels.crossfade = shownCrossfade(current->track, wanted);
        if (levels.crossfade) levels.fadeIn = 0;
        else if (frames) editor_->tell(tr("A crossfade needs a clip directly before this one, without a fade out and with more of its file after its end"));
    }
    if (levels != clip.levels) editor_->apply(PlaceClip{selected_, clip.placement, levels, clip.path});
    else Q_EMIT selectionChanged(); // the field shows what is stored
}

void Timeline::set(const QString& name, double value) {
    if (text().contains(name)) setText(name, value);
    else if (levels().contains(name)) setLevel(name, value);
    else if (grade().contains(name)) setGrade(name, value);
    else if (edge().contains(name)) setEdge(name, value);
    else if (name == QStringLiteral("strength")) setLook(value);
    else if (cover().contains(name)) setCover(name, value);
    else place(name, value);
}

void Timeline::adjust(const QString& name, double value, bool first) {
    if (editor_) step(first, [&] { set(name, value); });
}

void Timeline::step(bool first, const std::function<void()>& edit) {
    if (!first && adjusted_ == editor_->revision()) editor_->undo();
    adjusted_.reset();
    const std::uint64_t before = editor_->revision();
    edit();
    if (editor_->revision() != before) adjusted_ = editor_->revision();
}

std::optional<Clip> Timeline::partner() const {
    const auto current = chosen();
    if (!current || !current->clip.link) return std::nullopt;
    const auto sequence = editor_->sequence();
    for (const auto& track : sequence->tracks)
        if (track->kind != sequence->tracks[current->track]->kind)
            for (const Clip& clip : track->clips)
                if (clip.link == current->clip.link && !clip.cover && clip.text.content.empty()) return clip;
    return std::nullopt;
}

void Timeline::pickPartner() {
    if (const auto other = partner()) choose(*other, false);
    Q_EMIT selectionChanged();
    update();
}

QVariantMap Timeline::text() const {
    const auto current = chosen();
    if (!current || current->clip.text.content.empty()) return {};
    const Text& text = current->clip.text;
    return {{QStringLiteral("clip"), static_cast<qlonglong>(current->clip.id.value)},
            {QStringLiteral("content"), QString::fromStdString(text.content)},
            {QStringLiteral("size"), 100. * static_cast<double>(text.size.num()) / static_cast<double>(text.size.den())},
            {QStringLiteral("color"), QColor::fromRgb(text.color).name()},
            {QStringLiteral("box"), text.box},
            {QStringLiteral("font"), text.font.empty() ? QStringLiteral("Segoe UI") : QString::fromStdString(text.font)},
            {QStringLiteral("bold"), text.bold},
            {QStringLiteral("outline"), 100. * static_cast<double>(text.outline.num()) / static_cast<double>(text.outline.den())},
            {QStringLiteral("outlineColor"), QColor::fromRgb(text.outlineColor).name()}};
}

QVariantMap Timeline::findSilences(double level, double shortest, double margin) {
    forgetSilences();
    const auto problem = [](const QString& text) { return QVariantMap{{QStringLiteral("problem"), text}}; };
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    const Clip* sound = nullptr;
    if (sequence && selected_)
        for (const auto& track : sequence->tracks)
            if (track->kind == TrackKind::Audio)
                for (const Clip& clip : track->clips)
                    if (clip.id == selected_ || (!sound && linked(clip))) sound = &clip;
    if (!sound) return problem(tr("Select a sound, or a picture that has one"));
    const auto shape = shapes_.find(sound->asset);
    if (shape == shapes_.end() || !shape->second || !shape->second->whole()) return problem(tr("The sound is still being read"));
    const double limit = std::sqrt(std::pow(10, level / 20)); // as loudness() counts
    const auto frames = [&](double seconds) { return static_cast<std::int64_t>(std::ceil(seconds * framesPerSecond() - 1e-6)); };
    const std::int64_t least = std::max<std::int64_t>(1, frames(shortest)), kept = std::max<std::int64_t>(0, frames(margin));
    const Range all = sound->frames;
    std::int64_t total = 0;
    for (std::int64_t from = all.start; from < all.end; ++from) {
        std::int64_t end = from;
        while (end < all.end && loudness(*sequence, *sound, static_cast<double>(end), static_cast<double>(end + 1)) < limit) ++end;
        if (end - from >= least) {
            // At the ends of the clip there is no speech to keep a distance from.
            const Range part{from == all.start ? from : from + kept, end == all.end ? end : end - kept};
            if (part.start < part.end) {
                silences_.push_back(part);
                total += part.end - part.start;
            }
        }
        from = end;
    }
    if (total == all.end - all.start) {
        silences_.clear();
        return problem(tr("The whole clip is below this level"));
    }
    silent_ = sound->id;
    silentLink_ = sound->link;
    update();
    return {{QStringLiteral("count"), static_cast<int>(silences_.size())}, {QStringLiteral("seconds"), static_cast<double>(total) / framesPerSecond()}};
}

void Timeline::cutSilences() {
    if (editor_ && !silences_.empty()) editor_->apply(CutParts{silent_, std::exchange(silences_, {})});
}

void Timeline::forgetSilences() {
    silences_.clear();
    update();
}

void Timeline::select(ClipId clip) {
    selected_ = clip;
    selectedLink_ = {};
    others_.clear();
    otherLinks_.clear();
    gapTrack_ = {};
    Q_EMIT selectionChanged();
    update();
}

void Timeline::copySelected() {
    if (!chosen()) return;
    copies_.clear();
    for (const auto& track : editor_->sequence()->tracks)
        for (const Clip& clip : track->clips)
            if (follows(clip)) copies_.emplace_back(track->id, clip);
    Q_EMIT selectionChanged();
}

void Timeline::cutSelected() {
    if (!chosen()) return;
    copySelected();
    removeSelected();
}

void Timeline::paste() {
    if (!editor_ || copies_.empty()) return;
    const auto made = editor_->paste(copies_, playhead_);
    if (made.empty()) return;
    select(made.front());
    std::int64_t end = playhead_;
    for (const auto& track : editor_->sequence()->tracks)
        for (const Clip& clip : track->clips)
            if (std::ranges::find(made, clip.id) != made.end()) {
                end = std::max(end, clip.frames.end);
                if (clip.id != selected_) others_.insert(clip.id.value);
            }
    refreshOthers();
    Q_EMIT selectionChanged();
    goTo(end); // so that the next copy follows this one
    revealSelected();
}

void Timeline::pasteSettings() {
    if (!chosen() || copies_.empty()) return;
    std::vector<std::pair<TrackKind, Clip>> like;
    std::vector<ClipId> clips;
    int changed = 0;
    for (const auto& track : editor_->sequence()->tracks)
        for (const auto& [own, clip] : copies_)
            if (own == track->id) like.emplace_back(track->kind, clip);
    for (const auto& track : editor_->sequence()->tracks)
        for (const Clip& clip : track->clips)
            if (follows(clip)) {
                clips.push_back(clip.id);
                changed += styled(track->kind, clip, like) != clip;
            }
    if (changed == 0) editor_->tell(tr("Nothing to change: these clips are of another kind, or they have the copied settings already"));
    else if (editor_->apply(StyleClips{like, clips})) editor_->tell(tr("%n clip(s) have the copied settings now", nullptr, changed));
}

void Timeline::addText() {
    if (!editor_) return;
    if (const auto added = editor_->addText(playhead_, tr("Text"))) {
        select(*added);
        revealSelected();
    }
}

void Timeline::addCover() {
    if (!editor_) return;
    if (const auto added = editor_->addCover(playhead_)) {
        select(*added);
        revealSelected();
    }
}

QVariantMap Timeline::cover() const {
    const auto current = look();
    if (!current || !current->cover) return {};
    const Cover& cover = current->cover;
    const auto percent = [](const Rational& value) { return 100. * static_cast<double>(value.num()) / static_cast<double>(value.den()); };
    return {{QStringLiteral("width"), percent(cover.width)}, {QStringLiteral("height"), percent(cover.height)}, {QStringLiteral("blur"), percent(cover.blur)}};
}

void Timeline::setCover(const QString& field, double percent) {
    const auto current = look();
    if (!current || !current->cover) return;
    Cover cover = current->cover;
    const auto part = [&](double most) { return Rational(std::llround(std::clamp(percent, .1, most) * 10), 1000); };
    if (field == QStringLiteral("width")) cover.width = part(200);
    else if (field == QStringLiteral("height")) cover.height = part(200);
    else if (field == QStringLiteral("blur")) cover.blur = percent <= 0 ? Rational{0} : part(50);
    // The strength is the same all along the path.
    if (cover.blur != current->cover.blur) {
        const Clip whole = chosen()->clip;
        cover.width = whole.cover.width;
        cover.height = whole.cover.height;
        if (!editor_->apply(CoverClip{selected_, whole.placement, cover, whole.path})) Q_EMIT selectionChanged();
    } else if (cover == current->cover || !shape(current->placement, cover)) Q_EMIT selectionChanged();
}

void Timeline::coverAt(double x, double y, double width, double height) {
    const auto current = look();
    if (!current || !current->cover || !(std::abs(x) <= 1e4 && std::abs(y) <= 1e4 && std::abs(width) <= 1e6 && std::abs(height) <= 1e6)) return;
    const auto part = [](double percent) { return Rational(std::llround(percent * 10), 1000); };
    Placement placement = current->placement;
    placement.x = part(x);
    placement.y = part(y);
    const Cover cover{part(std::clamp(width, .1, 200.)), part(std::clamp(height, .1, 200.)), current->cover.blur};
    if (placement != current->placement || cover != current->cover) shape(placement, cover);
}

void Timeline::setText(const QString& field, const QVariant& value) {
    const auto current = chosen();
    if (!current || current->clip.text.content.empty()) return;
    Text text = current->clip.text;
    if (field == QStringLiteral("size")) text.size = Rational(std::llround(std::clamp(value.toDouble(), .1, 100.) * 10), 1000);
    else if (field == QStringLiteral("color")) text.color = QColor(value.toString()).rgb() & 0xffffff;
    else if (field == QStringLiteral("box")) text.box = value.toBool();
    else if (field == QStringLiteral("font")) text.font = value == QStringLiteral("Segoe UI") ? std::string() : value.toString().toStdString();
    else if (field == QStringLiteral("bold")) text.bold = value.toBool();
    else if (field == QStringLiteral("outline")) text.outline = Rational(std::llround(std::clamp(value.toDouble(), 0., 50.)), 100);
    else if (field == QStringLiteral("outlineColor")) text.outlineColor = QColor(value.toString()).rgb() & 0xffffff;
    if (text == current->clip.text || !editor_->apply(WriteText{selected_, text})) Q_EMIT selectionChanged(); // shows what is stored
}

void Timeline::styleTrack() {
    const auto current = chosen();
    if (!current || current->clip.text.content.empty()) return;
    const auto before = editor_->sequence();
    const auto same = [&](const Clip& clip) {
        Text text = current->clip.text;
        text.content = clip.text.content;
        return clip.text.content.empty() || (clip.text == text && clip.placement == current->clip.placement && clip.path == current->clip.path && clip.smooth == current->clip.smooth && clip.blend == current->clip.blend);
    };
    const auto changed = std::ranges::count_if(before->tracks[current->track]->clips, [&](const Clip& clip) { return !same(clip); });
    if (changed == 0) editor_->tell(tr("The other texts on this track already look like this one"));
    else if (editor_->apply(StyleTexts{selected_})) editor_->tell(tr("%n text(s) now look like this one", nullptr, static_cast<int>(changed)));
}

void Timeline::placeParts() {
    const auto current = chosen();
    if (grade().isEmpty()) return; // no picture from a file
    const auto before = editor_->sequence();
    const auto changed = std::ranges::count_if(before->tracks[current->track]->clips, [&](const Clip& clip) {
        return clip.asset == current->clip.asset && clip.text.content.empty() && !clip.cover &&
               (clip.placement != current->clip.placement || clip.path != current->clip.path || clip.smooth != current->clip.smooth);
    });
    if (changed == 0) editor_->tell(tr("The other parts of this recording are already there"));
    else if (editor_->apply(PlaceLike{selected_})) editor_->tell(tr("%n part(s) moved to the place of this one", nullptr, static_cast<int>(changed)));
}

void Timeline::write(qlonglong id, const QString& content) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence || content.isEmpty()) return;
    for (const auto& track : sequence->tracks)
        for (const Clip& clip : track->clips) {
            if (static_cast<qlonglong>(clip.id.value) != id) continue;
            Text text = clip.text;
            text.content = content.toStdString();
            if (text != clip.text) editor_->apply(WriteText{clip.id, text});
            return; // the edit replaced the clips
        }
}

bool Timeline::ramp(const Rational& from, const Rational& to, std::optional<bool> pitch) {
    const auto current = chosen();
    // Linked clips with other edges would need their own part of the ramp.
    for (const auto& track : editor_->sequence()->tracks)
        for (const Clip& clip : track->clips)
            if (linked(clip) && (clip.frames != current->clip.frames || clip.speed != current->clip.speed || clip.ramp != current->clip.ramp || clip.reversed != current->clip.reversed)) {
                editor_->tell(tr("The picture and its sound need the same start and end for this. Cut both at the same place first, or unlink them"));
                return false;
            }
    // At a cut, a speed has more digits than anybody typed.
    const auto near = [](const Rational& speed) { return speed.den() > 1000 ? Rational(std::max<std::int64_t>(1, std::llround(real(speed) * 1000)), 1000) : speed; };
    return editor_->apply(RampClip{selected_, near(from), near(to), pitch});
}

void Timeline::setReversed(bool reversed) {
    if (const auto current = chosen(); current && current->clip.reversed != reversed) editor_->apply(SpeedClip{selected_, current->clip.speed, reversed});
    Q_EMIT selectionChanged(); // the box shows what is stored
}

void Timeline::setKeepPitch(bool keep) {
    if (const auto current = chosen(); current && current->clip.levels.keepPitch != keep) editor_->apply(SpeedClip{selected_, current->clip.speed, current->clip.reversed, keep});
    Q_EMIT selectionChanged(); // the box shows what is stored
}

void Timeline::resetSelected() {
    const auto current = chosen();
    if (!current) return;
    Levels levels;
    levels.keepPitch = current->clip.levels.keepPitch; // belongs to the speed, which stays
    if (current->clip.placement != Placement{} || current->clip.levels != levels || !current->clip.path.empty()) editor_->apply(PlaceClip{selected_, {}, levels});
}

void Timeline::setPlayhead(std::int64_t frame) {
    playhead_ = std::max<std::int64_t>(0, frame);
    Q_EMIT viewChanged();
    if (const auto current = chosen(); current && !(current->clip.path.empty() && current->clip.levels.line.empty())) Q_EMIT selectionChanged(); // it is different here
    update();
}

void Timeline::setView(qreal origin, qreal zoom) {
    zoom_ = std::clamp(zoom, .02, 40.);
    origin_ = std::max(0., origin);
    Q_EMIT viewChanged();
    update();
}

void Timeline::setScroll(qreal scroll) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    const qreal all = sequence ? static_cast<qreal>(sequence->tracks.size()) * row : 0;
    scroll = std::clamp(scroll, 0., std::max(0., all - height()));
    if (scroll == scroll_) return;
    scroll_ = scroll;
    Q_EMIT scrollChanged();
    update();
}

void Timeline::reveal(int line) {
    const qreal top = line * row;
    setScroll(std::min(top, std::max(scroll_, top + row - height())));
}

void Timeline::revealSelected() {
    const auto current = chosen();
    const auto gap = chosenGap();
    if (!current && !gap) return;
    const auto order = lines(*editor_->sequence());
    reveal(static_cast<int>(std::find(order.begin(), order.end(), current ? current->track : gap->track) - order.begin()));
}

void Timeline::step(qint64 frames) { goTo(playhead_ + frames); }

void Timeline::goTo(qint64 frame) {
    setPlayhead(frame);
    const qreal x = (static_cast<qreal>(playhead_) - origin_) * zoom_;
    if (x < 0 || x > width()) setView(static_cast<qreal>(playhead_) - width() / zoom_ / 2, zoom_);
}

bool Timeline::goToTime(const QString& text) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return false;
    static const QRegularExpression time(QStringLiteral(R"(^([+-]?)(?:(\d{1,4}):)?(?:(\d{1,4}):)?(\d{1,6})(?:[.,](\d{1,6}))?$)"));
    static const QRegularExpression count(QStringLiteral(R"(^([+-]?)(\d{1,9}) ?f$)"), QRegularExpression::CaseInsensitiveOption);
    std::int64_t frames = 0;
    QString sign;
    if (const auto found = count.match(text.trimmed()); found.hasMatch()) {
        sign = found.captured(1);
        frames = found.captured(2).toLongLong();
    } else if (const auto parts = time.match(text.trimmed()); parts.hasMatch()) {
        sign = parts.captured(1);
        const bool hours = !parts.captured(3).isEmpty();
        const std::int64_t minutes = hours ? parts.captured(2).toLongLong() * 60 + parts.captured(3).toLongLong() : parts.captured(2).toLongLong();
        const std::int64_t micros = (minutes * 60 + parts.captured(4).toLongLong()) * 1000000 + parts.captured(5).leftJustified(6, QLatin1Char('0')).toLongLong();
        try {
            frames = floor(Rational(micros, 1000000) * sequence->rate + Rational{1, 2});
        } catch (const std::overflow_error&) {
            editor_->tell(tr("This time is too long"));
            return false;
        }
    } else {
        editor_->tell(tr("Write a time such as 1:15.5, +2 for two seconds later, or 120f for a frame"));
        return false;
    }
    goTo(std::min(sign.isEmpty() ? frames : playhead_ + (sign == QStringLiteral("-") ? -frames : frames), lengthOf(*sequence)));
    return true;
}

void Timeline::splitAtPlayhead() {
    if (editor_ && selected_) editor_->apply(SplitClip{selected_, playhead_});
}

void Timeline::freezeAtPlayhead() {
    const auto current = chosen();
    if (!current || !editor_->apply(FreezeFrame{selected_, playhead_, std::max<std::int64_t>(1, std::llround(2 * framesPerSecond()))})) return;
    // The still picture is selected, so that its length can be changed at once.
    const auto sequence = editor_->sequence();
    for (const auto& track : sequence->tracks)
        for (const Clip& clip : track->clips)
            if (held(clip) && clip.frames.start == playhead_ && clip.asset == current->clip.asset) {
                choose(clip, false);
                Q_EMIT selectionChanged();
                return update();
            }
}

void Timeline::setMarkIn() {
    markIn_ = playhead_;
    if (markOut_ >= 0 && markOut_ <= markIn_) markOut_ = -1;
    Q_EMIT viewChanged();
    update();
}

void Timeline::setMarkOut() {
    markOut_ = playhead_ + 1;
    if (markIn_ >= markOut_) markIn_ = -1;
    Q_EMIT viewChanged();
    update();
}

QVariantList Timeline::markers() const {
    QVariantList result;
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr)
        for (const auto& [frame, name] : sequence->markers)
            result.push_back(QVariantMap{{QStringLiteral("frame"), static_cast<qlonglong>(frame)}, {QStringLiteral("name"), QString::fromStdString(name)}});
    return result;
}

void Timeline::toggleMarker() {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (sequence) editor_->setMarker(playhead_, sequence->markers.contains(playhead_) ? std::nullopt : std::optional(QString()));
}

void Timeline::nameMarker(qint64 frame, const QString& name) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return;
    const auto marker = sequence->markers.find(frame);
    if (marker != sequence->markers.end() && marker->second != name.toStdString()) editor_->setMarker(frame, name);
}

QVariantMap Timeline::chapters() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    const auto [text, complete] = sequence ? librestory::chapters(*sequence, tr("Start").toStdString()) : Chapters{};
    return {{QStringLiteral("text"), QString::fromStdString(text)}, {QStringLiteral("complete"), complete}};
}

void Timeline::goToMarker(int direction) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return;
    const auto& markers = sequence->markers;
    if (const auto next = direction > 0 ? markers.upper_bound(playhead_) : markers.lower_bound(playhead_); direction > 0) {
        if (next != markers.end()) goTo(next->first);
    } else if (next != markers.begin()) {
        goTo(std::prev(next)->first);
    }
}

void Timeline::clearMarks() {
    markIn_ = markOut_ = -1;
    Q_EMIT viewChanged();
    update();
}

void Timeline::removeSelected(bool close) {
    if (editor_ && selected_) editor_->apply(RemoveClip{selected_, close, others()});
    else if (chosenGap()) editor_->apply(CloseGap{gapTrack_, gapFrame_});
}

void Timeline::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return event->ignore(); // the menu's handler lets others in
    forceActiveFocus(Qt::MouseFocusReason);
    const auto target = hit(event->position());
    if (event->modifiers() & Qt::ControlModifier) {
        if (target) toggle(target->clip);
        return;
    }
    single_ = target && !others_.empty();
    edge_ = target ? edgeAt(target->clip, event->position()) : Edge::None; // handles need the selection from before
    if (edge_ == Edge::Point) point_ = *pointAt(target->clip, event->position());
    drag_ = 0;
    dragTrack_.reset();
    grabbed_.reset();
    if (target) grabbed_ = event->position();
    beforeGrab_ = playhead_;
    pick(event->position().x(), event->position().y());
    // Alt keeps everything around the clip in place.
    const bool exact = target && event->modifiers() & Qt::AltModifier;
    cut_ = exact && (edge_ == Edge::Head || edge_ == Edge::Tail) ? cutAt(*target, edge_) : std::nullopt;
    slip_ = exact && edge_ == Edge::None && target->clip.text.content.empty() && !target->clip.cover;
}

void Timeline::pick(qreal x, qreal y) {
    const auto target = hit({x, y});
    if (target) choose(target->clip, !others_.empty() && follows(target->clip));
    else select({});
    const auto empty = target ? std::nullopt : trackAt(y);
    gapTrack_ = empty ? editor_->sequence()->tracks[*empty]->id : TrackId{};
    gapFrame_ = frameAt(x);
    Q_EMIT selectionChanged();
    setPlayhead(frameAt(x));
}

void Timeline::choose(const Clip& clip, bool add) {
    if (!add) others_.clear();
    else if (selected_ && selected_ != clip.id) others_.insert(selected_.value);
    others_.erase(clip.id.value);
    selected_ = clip.id;
    selectedLink_ = clip.link;
    gapTrack_ = {};
    refreshOthers();
}

void Timeline::toggle(const Clip& clip) {
    if (!follows(clip)) {
        choose(clip, true);
    } else {
        // Its linked clips go too, because they were shown as selected.
        const bool first = linked(clip);
        std::optional<Clip> next;
        for (const auto& track : editor_->sequence()->tracks)
            for (const Clip& other : track->clips) {
                if (other.id == clip.id || (clip.link && other.link == clip.link)) others_.erase(other.id.value);
                else if (!next && others_.contains(other.id.value)) next = other;
            }
        if (first) {
            selected_ = {};
            selectedLink_ = {};
            if (next) choose(*next, true);
        }
        refreshOthers();
    }
    Q_EMIT selectionChanged();
    update();
}

void Timeline::refreshOthers() {
    std::set<std::uint64_t> kept;
    otherLinks_.clear();
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr; sequence && selected_ && !others_.empty())
        for (const auto& track : sequence->tracks)
            for (const Clip& clip : track->clips)
                if (others_.contains(clip.id.value)) {
                    kept.insert(clip.id.value);
                    if (clip.link) otherLinks_.insert(clip.link.value);
                }
    others_ = std::move(kept);
}

std::vector<ClipId> Timeline::others() const {
    std::vector<ClipId> ids;
    for (const auto id : others_) ids.push_back({id});
    return ids;
}

QVariantMap Timeline::selection() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence || !selected_) return {{QStringLiteral("count"), 0}};
    int count = 0, tracks = 0;
    std::set<std::uint64_t> links;
    for (const auto& track : sequence->tracks) {
        const int before = count;
        for (const Clip& clip : track->clips)
            if (follows(clip)) {
                ++count;
                links.insert(clip.link.value);
            }
        tracks += count > before;
    }
    const bool one = links.size() == 1 && !links.contains(0);
    return {{QStringLiteral("count"), count}, {QStringLiteral("several"), !others_.empty()}, {QStringLiteral("linkable"), !one && count > 1 && tracks == count},
            {QStringLiteral("linked"), links.size() > 1 || one}, {QStringLiteral("partner"), partner().has_value()},
            {QStringLiteral("name"), chosen() ? label(*sequence, chosen()->clip) : QString()}};
}

void Timeline::selectFrom(qint64 frame) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return;
    select({});
    for (const auto& track : sequence->tracks) {
        if (track->state.locked) continue;
        for (const Clip& clip : track->clips) {
            if (clip.frames.start < frame) continue;
            if (selected_) others_.insert(clip.id.value);
            else choose(clip, false);
        }
    }
    refreshOthers();
    Q_EMIT selectionChanged();
    update();
}

void Timeline::link(bool together) {
    if (!chosen()) return;
    auto clips = others();
    clips.push_back(selected_);
    editor_->apply(LinkClips{clips, together});
}

void Timeline::pickLine(int direction, bool add) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return;
    const auto order = lines(*sequence);
    const auto count = static_cast<std::ptrdiff_t>(order.size());
    const auto current = chosen();
    const auto gap = chosenGap();
    std::ptrdiff_t line = direction > 0 ? 0 : count - 1;
    if (current || gap) {
        line = std::find(order.begin(), order.end(), current ? current->track : gap->track) - order.begin();
        if (current ? onSelected() : gap->frames.contains(playhead_)) line += direction;
    }
    for (; line >= 0 && line < count; line += direction) {
        const Track& track = *sequence->tracks[order[static_cast<std::size_t>(line)]];
        const auto clip = std::ranges::find_if(track.clips, [&](const Clip& c) { return c.frames.contains(playhead_); });
        if (clip == track.clips.end() && !gapAt(track, playhead_)) continue;
        const bool found = clip != track.clips.end();
        if (add && !found) continue; // a gap is not one of several
        if (found) {
            choose(*clip, add);
        } else {
            select({});
            gapTrack_ = track.id;
            gapFrame_ = playhead_;
        }
        Q_EMIT selectionChanged();
        revealSelected();
        return update();
    }
}

void Timeline::moveSelected(qint64 frames) {
    if (chosen()) editor_->apply(MoveClip{selected_, frames, {}, others()});
}

void Timeline::moveSelectedLine(int direction) {
    const auto current = chosen();
    if (!current) return;
    if (!others_.empty()) return editor_->tell(tr("One clip at a time can go to another track"));
    const auto sequence = editor_->sequence();
    const auto order = lines(*sequence);
    const auto line = std::find(order.begin(), order.end(), current->track) - order.begin() + direction;
    if (line < 0 || line >= static_cast<std::ptrdiff_t>(order.size())) return;
    const Track& track = *sequence->tracks[order[static_cast<std::size_t>(line)]];
    if (track.kind == sequence->tracks[current->track]->kind) {
        editor_->apply(MoveClip{selected_, 0, track.id});
        revealSelected();
    }
}

void Timeline::trimToPlayhead(bool head) {
    const auto current = chosen();
    if (!current || grabbed_) return;
    const Range& frames = current->clip.frames;
    if (head ? playhead_ >= frames.end : playhead_ <= frames.start) return editor_->tell(tr("The playhead is on the other side of the clip"));
    edge_ = head ? Edge::Head : Edge::Tail;
    const std::int64_t delta = trimmableTogether(playhead_ - (head ? frames.start : frames.end));
    edge_ = Edge::None;
    if (!delta) return;
    if (head) editor_->apply(TrimHead{selected_, delta});
    else editor_->apply(TrimTail{selected_, delta});
}

void Timeline::goToEdit(int direction) {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return;
    std::optional<std::int64_t> best;
    const auto offer = [&](std::int64_t frame) {
        if (direction > 0 ? frame > playhead_ && (!best || frame < *best) : frame < playhead_ && (!best || frame > *best)) best = frame;
    };
    offer(0);
    for (const auto& track : sequence->tracks)
        for (const auto& clip : track->clips) {
            offer(clip.frames.start);
            offer(clip.frames.end);
        }
    if (best) goTo(*best);
}

qreal Timeline::length() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    return sequence ? static_cast<qreal>(lengthOf(*sequence)) / framesPerSecond() : 0;
}

void Timeline::poster() {
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr)
        for (const auto& track : sequence->tracks)
            for (const Clip& clip : track->clips)
                if (track->kind == TrackKind::Video && !clip.cover && clip.text.content.empty())
                    if (const auto key = thumbnailOf(QString::fromStdString(sequence->assets.at(clip.asset).file)))
                        if (const QImage image = thumbnails_.nearest(*key); !image.isNull()) {
                            editor_->keepPoster(image);
                            posted_ = true;
                            return;
                        }
}

void Timeline::goToEnd() {
    if (const auto sequence = editor_ ? editor_->sequence() : nullptr) goTo(lengthOf(*sequence));
}

void Timeline::zoomBy(qreal steps) {
    const qreal shown = (static_cast<qreal>(playhead_) - origin_) * zoom_;
    const qreal x = shown >= 0 && shown <= width() ? shown : width() / 2, anchor = origin_ + x / zoom_;
    const qreal zoom = std::clamp(zoom_ * std::pow(1.2, steps), .02, 40.);
    setView(anchor - x / zoom, zoom);
}

void Timeline::zoomToFit() {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (const std::int64_t frames = sequence ? lengthOf(*sequence) : 0) setView(0, width() * .98 / static_cast<qreal>(frames));
}

void Timeline::mouseMoveEvent(QMouseEvent* event) {
    const qreal x = event->position().x();
    if (!grabbed_) {
        setPlayhead(frameAt(x));
        return;
    }
    // A click that shakes a little is not a move.
    const qreal distance = x - grabbed_->x(), y = event->position().y();
    const int shake = QGuiApplication::styleHints()->startDragDistance();
    // Hidden tracks come into view when a clip is dragged beyond the edge.
    if (edge_ == Edge::None && others_.empty() && (y < 0 || y > height())) setScroll(scroll_ + (y < 0 ? -row : row) / 4);
    dragTrack_ = edge_ != Edge::None || std::abs(y - grabbed_->y()) < shake ? std::nullopt : dropTrack(y);
    snapped_.reset();
    // A click moves the playhead. A drag leaves it, so that clips can be brought to it.
    if ((dragTrack_ || std::abs(distance) >= shake) && beforeGrab_) setPlayhead(*std::exchange(beforeGrab_, std::nullopt));
    if (drag_ == 0 && std::abs(distance) < shake) {
        update();
        return;
    }
    drag_ = std::llround(distance / zoom_);
    if (edge_ == Edge::FadeIn || edge_ == Edge::FadeOut) {
        const auto target = chosen();
        drag_ = target ? fadable(target->clip, drag_) : 0;
    } else if (edge_ == Edge::Point) {
        const auto target = chosen();
        drag_ = target ? movable(target->clip, drag_) : 0;
    } else if (slip_) {
        drag_ = -slippable(-drag_);
    } else if (!(event->modifiers() & Qt::ShiftModifier)) {
        drag_ = snap(drag_);
    }
    if (edge_ == Edge::Head || edge_ == Edge::Tail) {
        const std::int64_t wanted = std::exchange(drag_, cut_ ? rollable(*cut_, drag_) : trimmableTogether(drag_));
        if (drag_ != wanted) snapped_.reset();
    }
    update();
}

void Timeline::mouseReleaseEvent(QMouseEvent*) {
    const std::int64_t delta = std::exchange(drag_, 0);
    const auto line = std::exchange(dragTrack_, std::nullopt);
    const bool moved = grabbed_ && (delta || line);
    grabbed_.reset();
    snapped_.reset();
    // One drag is one edit, so one undo takes it back.
    const Edge edge = std::exchange(edge_, Edge::None);
    const auto cut = std::exchange(cut_, std::nullopt);
    const bool slip = std::exchange(slip_, false);
    if (std::exchange(single_, false) && !moved)
        if (const auto target = chosen()) {
            choose(target->clip, false);
            Q_EMIT selectionChanged();
        }
    if (!moved && edge == Edge::Point)
        if (const auto target = chosen(); target && point_ < moments(target->clip).size()) goTo(frameOf(*editor_->sequence(), target->clip, moments(target->clip)[point_]));
    if (!moved || !editor_) return update();
    if (edge == Edge::Point) movePoint(delta);
    else if (cut) editor_->apply(RollTail{cut->left, delta});
    else if (slip) slipSelected(-delta);
    else if (edge == Edge::Head) editor_->apply(TrimHead{selected_, delta});
    else if (edge == Edge::Tail) editor_->apply(TrimTail{selected_, delta});
    else if (edge != Edge::None) {
        if (const auto target = chosen()) {
            const bool in = edge == Edge::FadeIn;
            setLevel(in ? QStringLiteral("fadeIn") : QStringLiteral("fadeOut"),
                     static_cast<double>(in ? target->clip.levels.fadeIn + delta : target->clip.levels.fadeOut - delta) / framesPerSecond());
        }
    } else editor_->apply(MoveClip{selected_, delta, line ? editor_->sequence()->tracks[*line]->id : TrackId{}, others()});
    update();
}

void Timeline::mouseUngrabEvent() {
    grabbed_.reset();
    snapped_.reset();
    drag_ = 0;
    edge_ = Edge::None;
    cut_.reset();
    slip_ = false;
    dragTrack_.reset();
    update();
}

void Timeline::hoverMoveEvent(QHoverEvent* event) {
    const auto target = hit(event->position());
    if (target && edgeAt(target->clip, event->position()) != Edge::None) setCursor(Qt::SizeHorCursor);
    else unsetCursor();
}

void Timeline::wheelEvent(QWheelEvent* event) {
    const qreal steps = (event->angleDelta().y() + event->angleDelta().x()) / 120.;
    if (event->modifiers() & Qt::ControlModifier) {
        // The frame under the pointer stays in place.
        const qreal x = event->position().x();
        const qreal anchor = origin_ + x / zoom_;
        const qreal zoom = std::clamp(zoom_ * std::pow(1.2, steps), .02, 40.);
        setView(anchor - x / zoom, zoom);
    } else if (event->modifiers() & Qt::ShiftModifier) {
        setScroll(scroll_ - steps * row);
    } else {
        setView(origin_ - steps * 60 / zoom_, zoom_);
    }
}

void Timeline::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    setScroll(scroll_);
    update();
}

QSGNode* Timeline::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* drawn = static_cast<Drawn*>(old);
    if (!drawn) drawn = new Drawn;
    if (const qreal ratio = window()->effectiveDevicePixelRatio(); ratio != drawn->ratio) {
        drawn->names.clear();
        drawn->ratio = ratio;
    }
    std::vector<Box> boxes, front; // behind the pictures and the names, and before them
    std::vector<Tile> film, names;
    std::vector<Thumbnails::Key> wanted;
    const QStringList missing = editor_ ? editor_->missing() : QStringList();
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    const auto order = sequence ? lines(*sequence) : std::vector<std::size_t>{};
    // A moved group may enter the view from outside, so look further by the drag distance.
    const std::int64_t reach = std::abs(drag_);
    const auto gap = chosenGap();
    const std::int64_t first = frameAt(0) - reach, last = frameAt(width()) + 1 + reach;
    for (std::size_t line = 0; line < order.size(); ++line) {
        const Track& track = *sequence->tracks[order[line]];
        const qreal top = static_cast<qreal>(line) * row - scroll_;
        if (top + row <= 0 || top >= height()) continue;
        boxes.push_back({{0, top + 1, width(), row - 2}, QColor(0x20, 0x26, 0x2e)});
        if (gap && gap->track == order[line]) {
            const qreal left = std::max(-2., (static_cast<qreal>(gap->frames.start) - origin_) * zoom_);
            const qreal right = std::min(width() + 2, (static_cast<qreal>(gap->frames.end) - origin_) * zoom_);
            const QRectF frame(left, top + 3, std::max(1., right - left), row - 6);
            if (right > left) boxes.push_back({frame, QColor(0xff, 0xb3, 0x63)});
            if (right > left + 5) boxes.push_back({frame.adjusted(2, 2, -2, -2), QColor(0x3a, 0x43, 0x4e)});
        }
        const bool heard = active(*sequence, track);
        const auto& clips = track.clips;
        qreal covered = -2;
        auto clip = std::partition_point(clips.begin(), clips.end(),
                                         [&](const Clip& c) { return c.frames.end <= first; });
        for (; clip != clips.end() && clip->frames.start < last; ++clip) {
            if (dragTrack_ && clip->id == selected_) continue; // drawn on its new track below
            const bool chosen = follows(*clip);
            const auto shift = static_cast<qreal>(!cut_ && (edge_ == Edge::None && !slip_ ? chosen : linked(*clip)) ? drag_ : 0);
            qreal head = !slip_ && (edge_ == Edge::None || edge_ == Edge::Head) ? shift : 0, tail = !slip_ && (edge_ == Edge::None || edge_ == Edge::Tail) ? shift : 0;
            if (cut_ && cut_->before(*clip)) tail = static_cast<qreal>(drag_);
            if (cut_ && cut_->after(*clip)) head = static_cast<qreal>(drag_);
            const qreal left = std::max(-2., (static_cast<qreal>(clip->frames.start) + head - origin_) * zoom_);
            const qreal right = std::min(width() + 2, (static_cast<qreal>(clip->frames.end) + tail - origin_) * zoom_);
            // Clips that end inside the last drawn pixel add nothing. This bounds the
            // number of rectangles by the width of the view.
            if (right <= left || (!chosen && right < covered + 1)) continue;
            covered = std::max(covered, right);
            const QRectF frame(left, top + 3, std::max(1., right - left - (right - left > 4 ? 1 : 0)), row - 6);
            const QColor color = !heard ? QColor(0x3a, 0x40, 0x48) : !clip->text.content.empty() ? QColor(0x6b, 0x4f, 0x86) : clip->cover ? QColor(0x77, 0x5c, 0x33) : track.kind == TrackKind::Video ? QColor(0x30, 0x59, 0x81) : QColor(0x19, 0x66, 0x5f);
            boxes.push_back({frame, chosen ? QColor(0xff, 0xb3, 0x63) : color});
            if (chosen && frame.width() > 5) boxes.push_back({frame.adjusted(2, 2, -2, -2), color});
            if (track.kind == TrackKind::Audio) {
                // The sound stays in place when an edge is dragged.
                const qreal moved = edge_ == Edge::None ? shift : 0;
                const auto volumes = volumeLine(*clip);
                for (qreal x = std::floor(std::max(left, 0.) / 2) * 2 + 2; x + 2 <= std::min(right - 2, width()); x += 2) {
                    const qreal frames = origin_ + x / zoom_ - moved;
                    const qreal height = std::round(15 * loudness(*sequence, *clip, frames, frames + 2 / zoom_, along(volumes, sourceAt(*sequence, *clip, frames + 1 / zoom_ - static_cast<qreal>(clip->frames.start)))));
                    if (height > 0) boxes.push_back({{x, top + row / 2 - height, 2, 2 * height}, heard ? QColor(0x4f, 0xb3, 0xa6) : QColor(0x6a, 0x72, 0x7c)});
                }
            }
            if (track.kind == TrackKind::Video && heard && !clip->cover && clip->text.content.empty() && !missing.contains(QString::fromStdString(sequence->assets.at(clip->asset).file))) {
                const QRectF inside = frame.adjusted(chosen ? 2 : 0, chosen ? 2 : 0, chosen ? -2 : 0, -strip);
                this->film(*sequence, *clip, inside, edge_ == Edge::None ? shift : 0, film, wanted);
            }
            // The name stays in view while a part of the clip is.
            const qreal begin = std::max(left, 0.) + (clip->id == selected_ ? 14 : 2), room = std::min(right, width()) - 3 - begin;
            if (room > 24)
                if (const QString name = label(*sequence, *clip); !name.isEmpty()) {
                    auto& image = drawn->names[name];
                    if (image.isNull()) image = written(name, drawn->ratio);
                    const QSizeF whole = image.deviceIndependentSize(), part(std::min(room, whole.width()), whole.height());
                    names.push_back({{QPointF(begin, top + 5), part}, {{}, part * drawn->ratio}, image});
                }
            if (clip->id == silent_ || (silentLink_ && clip->link == silentLink_))
                for (const Range& part : silences_) {
                    const qreal from = std::max(left, (static_cast<qreal>(part.start) - origin_) * zoom_);
                    const qreal to = std::min(right, (static_cast<qreal>(part.end) - origin_) * zoom_);
                    if (to > from) front.push_back({{from, top + 3, std::max(1., to - from), row - 6}, QColor(0x8a, 0x3b, 0x3b)});
                }
            // A lighter start shows a crossfade, as far as it is possible.
            if (clip->levels.crossfade && !drag_) {
                const auto end = clip->frames.start + shownCrossfade(order[line], *clip);
                const qreal low = std::max(left, 0.), high = std::min(right, (static_cast<qreal>(end) - origin_) * zoom_);
                if (high > low + 4) front.push_back({{low + 2, top + 5, high - low - 4, row - 10}, QColor(0x5f, 0x8f, 0xb8)});
            }
            // The points of a movement or of a volume. More of them than pixels add nothing.
            qreal point = left - row;
            const auto points = moments(*clip);
            if (!drag_ || edge_ == Edge::None || edge_ == Edge::Point)
                for (std::size_t i = 0; i < points.size(); ++i) {
                    const std::int64_t at = frameOf(*sequence, *clip, points[i]) + (edge_ == Edge::Point && chosen && i == point_ ? drag_ : 0);
                    if (at < clip->frames.start || at >= clip->frames.end) continue;
                    const qreal middle = (static_cast<qreal>(at) + .5 + shift - origin_) * zoom_;
                    if (middle < left || middle > right || std::abs(middle - point) < 2) continue;
                    point = middle;
                    front.push_back({{middle - 2, top + row - 14, 5, 7}, QColor(0xf1, 0xf4, 0xf7)});
                }
            // A line along the top shows how long a fade lasts.
            Clip shown = *clip;
            if (clip->id == selected_ && edge_ == Edge::FadeIn) shown.levels.fadeIn += drag_;
            if (clip->id == selected_ && edge_ == Edge::FadeOut) shown.levels.fadeOut -= drag_;
            const qreal in = (static_cast<qreal>(shown.frames.start + shown.levels.fadeIn) + head - origin_) * zoom_;
            const qreal out = (static_cast<qreal>(shown.frames.end - shown.levels.fadeOut) + tail - origin_) * zoom_;
            const QColor bar(0xc9, 0xd6, 0xe4);
            if (shown.levels.fadeIn && in > left) front.push_back({{left, top + 5, std::min(in, right) - left, 3}, bar});
            if (shown.levels.fadeOut && out < right) front.push_back({{std::max(out, left), top + 5, right - std::max(out, left), 3}, bar});
            if (clip->id == selected_ && (!drag_ || edge_ == Edge::FadeIn || edge_ == Edge::FadeOut))
                for (const Edge fade : {Edge::FadeIn, Edge::FadeOut})
                    if (const QRectF box = handle(shown, fade); !box.isEmpty()) front.push_back({box.translated(0, top), QColor(0xf1, 0xf4, 0xf7)});
        }
    }
    if (const auto moved = dragTrack_ ? chosen() : std::nullopt) {
        const auto line = std::find(order.begin(), order.end(), *dragTrack_) - order.begin();
        const qreal left = std::max(-2., (static_cast<qreal>(moved->clip.frames.start + drag_) - origin_) * zoom_);
        const qreal right = std::min(width() + 2, (static_cast<qreal>(moved->clip.frames.end + drag_) - origin_) * zoom_);
        if (right > left) front.push_back({{left, static_cast<qreal>(line) * row - scroll_ + 3, std::max(1., right - left), row - 6}, QColor(0xff, 0xb3, 0x63)});
    }
    const qreal x = (static_cast<qreal>(playhead_) - origin_) * zoom_;
    if (!order.empty()) front.push_back({{x, 0, 2, std::min(height(), static_cast<qreal>(order.size()) * row)}, QColor(0xf1, 0xf4, 0xf7)});

    if (snapped_) front.push_back({{(static_cast<qreal>(*snapped_) - origin_) * zoom_, 0, 2, std::min(height(), static_cast<qreal>(order.size()) * row)}, QColor(0x65, 0xc7, 0xff)});

    thumbnails_.want(this, std::move(wanted));
    if (drawn->names.size() > 1000) drawn->names.clear();

    // Plain rectangles and pictures, because the software renderer ignores custom geometry.
    const auto rectangles = [&](Drawn::Layer layer, const std::vector<Box>& list) {
        fill<QSGRectangleNode>(drawn->layers[layer], list, [&] { return window()->createRectangleNode(); }, [](QSGRectangleNode& node, const Box& box) {
            node.setRect(box.rect);
            node.setColor(box.color);
        });
    };
    std::map<qint64, std::unique_ptr<QSGTexture>> before = std::exchange(drawn->textures, {});
    const auto pictures = [&](Drawn::Layer layer, const std::vector<Tile>& list) {
        fill<QSGImageNode>(drawn->layers[layer], list, [&] {
            QSGImageNode* node = window()->createImageNode();
            node->setFiltering(QSGTexture::Linear);
            return node;
        }, [&](QSGImageNode& node, const Tile& tile) {
            auto& texture = drawn->textures[tile.image.cacheKey()];
            if (!texture) {
                if (const auto known = before.find(tile.image.cacheKey()); known != before.end()) texture = std::move(known->second);
                else texture.reset(window()->createTextureFromImage(tile.image));
            }
            node.setTexture(texture.get());
            node.setSourceRect(tile.source);
            node.setRect(tile.rect);
        });
    };
    rectangles(Drawn::Back, boxes);
    pictures(Drawn::Film, film);
    pictures(Drawn::Names, names);
    rectangles(Drawn::Front, front);
    return drawn;
}

} // namespace librestory
