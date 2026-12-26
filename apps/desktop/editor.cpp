// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/editor.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStringDecoder>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <string_view>

#include "apps/desktop/media_service.hpp"
#include "core/edit/subtitles.hpp"
#include "engine/video/cube.hpp"

namespace librestory {
namespace {

const Rational stillLength{5}; // seconds of a still picture after its import

QString explain(Error error) {
    switch (error) {
    case Error::Overlap: return Editor::tr("Another clip is in the way");
    case Error::BeforeStart: return Editor::tr("A clip cannot start before zero");
    case Error::OutsideSource: return Editor::tr("The source has no more material there");
    case Error::EmptyClip: return Editor::tr("A clip needs at least one frame");
    case Error::InvalidArgument: return Editor::tr("This value is not possible here");
    case Error::NoEditPoint: return Editor::tr("There is nothing to cut at this position");
    case Error::LockedTrack: return Editor::tr("A linked clip is on a locked track");
    case Error::WorkerStopped: return Editor::tr("The decoder stopped while reading this file");
    case Error::AlreadyExists: return Editor::tr("This folder already contains a project");
    case Error::NotFound: return Editor::tr("This folder contains no project");
    case Error::InUse: return Editor::tr("The project is open in another window, or the folder cannot be written");
    case Error::WriteFailed: return Editor::tr("Could not write to the disk");
    case Error::Damaged: return Editor::tr("The project is damaged and could not be recovered. Nothing was changed");
    case Error::NewerVersion: return Editor::tr("The project was made with a newer version. Nothing was changed");
    case Error::UnsupportedMedia: return Editor::tr("No picture or sound that can be read was found");
    case Error::DecodeFailed: return Editor::tr("The file is damaged or incomplete");
    case Error::LimitReached: return Editor::tr("Reading took too long");
    default: return Editor::tr("The edit was refused: %1").arg(QString::fromUtf8(name(error).data()));
    }
}

std::filesystem::path path(const QUrl& url) { return url.toLocalFile().toStdWString(); }

std::int64_t ceiling(const Rational& value) { return -floor(Rational{0} - value); }

bool isSubtitles(const std::filesystem::path& file) {
    return QString::fromStdWString(file.extension().wstring()).compare(QStringLiteral(".srt"), Qt::CaseInsensitive) == 0;
}

// All texts and covers share one asset. It is long enough to extend them on both sides.
AssetId ownAsset(Session& session) {
    const Asset endless{Rational{-100'000}, Rational{100'000}};
    const auto sequence = session.snapshot();
    for (const auto& [id, known] : sequence->assets)
        if (known == endless) return id;
    return *session.addAsset(endless);
}

QString windows1252(QByteArrayView bytes) {
    // Latin-1 has control codes where this one has quotes, dashes and the euro sign.
    static constexpr char16_t special[] = {0x20ac, 0x81, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d, 0x017d, 0x8f,
                                           0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d, 0x017e, 0x0178};
    QString text = QString::fromLatin1(bytes);
    for (QChar& c : text)
        if (c.unicode() >= 0x80 && c.unicode() < 0xa0) c = QChar(special[c.unicode() - 0x80]);
    return text;
}

// ponytail: opening reads every packet, so a huge recording can take minutes.
constexpr ReadLimits importLimits{.open = std::chrono::minutes{30}};

QString fileName(const std::string& stored) { return QString::fromStdString(stored).section(QLatin1Char('/'), -1); }

// The stream for each asset that used a file, if another file can stand in for it.
std::optional<std::map<AssetId, int>> replacement(const Sequence& sequence, const std::string& file, const MediaSource& source) {
    std::map<AssetId, int> streams;
    const Rational little = Rational{2} / sequence.rate; // containers round their timestamps
    std::set<int> sounds, pictures; // the streams that the edit needs
    for (const auto& track : sequence.tracks)
        for (const Clip& clip : track->clips)
            if (const Asset& asset = sequence.assets.at(clip.asset); asset.file == file) (track->kind == TrackKind::Audio ? sounds : pictures).insert(asset.stream);
    const auto find = [](const std::optional<StreamExtent>& first, const std::vector<StreamExtent>& more, int stream, std::size_t needed) -> const StreamExtent* {
        if (first && first->stream == stream) return &*first;
        for (const auto& other : more)
            if (other.stream == stream) return &other;
        // Another file can count its streams in another way. That is only clear for one.
        return first && needed <= 1 ? &*first : nullptr;
    };
    const auto soundOf = [&](int stream) { return find(source.audio, source.others, stream, sounds.size()); };
    const auto pictureOf = [&](int stream) { return find(source.video, source.pictures, stream, pictures.size()); };
    for (const auto& track : sequence.tracks)
        for (const Clip& clip : track->clips) {
            const Asset& asset = sequence.assets.at(clip.asset);
            if (asset.file != file || streams.contains(clip.asset)) continue;
            const StreamExtent* extent = track->kind == TrackKind::Audio ? soundOf(asset.stream) : pictureOf(asset.stream);
            if (!extent || extent->start > asset.start + little || extent->end + little < asset.end) return std::nullopt;
            streams.emplace(clip.asset, extent->stream);
        }
    // Those that only the undo history still uses follow, if they can.
    for (const auto& [id, asset] : sequence.assets) {
        if (asset.file != file || streams.contains(id)) continue;
        const StreamExtent *sound = soundOf(asset.stream), *picture = pictureOf(asset.stream);
        streams.emplace(id, sound && (!picture || sound->stream == asset.stream) ? sound->stream : picture ? picture->stream : asset.stream);
    }
    return streams;
}

// Linked picture and sound cuts, with an overlay on every fourth pair.
Result<Session> sample() {
    auto created = Session::create({30000, 1001}, 48000);
    if (!created) return created.error();
    Session session = std::move(created).value();
    const auto asset = session.addAsset({Rational{0}, Rational{3600}});
    if (!asset) return asset.error();
    const TrackId picture = session.addTrack(TrackKind::Video);
    const TrackId overlay = session.addTrack(TrackKind::Video);
    const TrackId sound = session.addTrack(TrackKind::Audio);
    std::vector<InsertClip> inserts;
    std::int64_t start = 0;
    for (std::int64_t i = 0; i < 40; ++i) {
        const std::int64_t length = 60 + i * 37 % 90;
        const Clip clip{{}, session.newLink(), *asset, {start, start + length}, Rational{i * 10}, Rational{1}, false};
        inserts.push_back({picture, clip});
        inserts.push_back({sound, clip});
        if (i % 4 == 1) {
            Clip title = clip;
            title.link = {};
            title.frames = {start + 15, start + 45};
            inserts.push_back({overlay, title});
        }
        start += length + (i % 5 == 4 ? 30 : 0);
    }
    if (const auto inserted = session.apply(session.revision(), inserts); !inserted) return inserted.error();
    // The sample is the starting point, not an edit to undo.
    return Session::restore(*session.snapshot(), session.revision(), session.nextId());
}

} // namespace

Editor::Editor(std::shared_ptr<Files> files, QObject* parent) : QObject(parent), files_(std::move(files)) {
    connect(this, &Editor::changed, this, &Editor::listMedia);
}

void Editor::listMedia() {
    QVariantList now;
    std::set<std::string_view> listed;
    const auto sequence = session_ ? session_->snapshot() : nullptr;
    if (sequence)
        for (const auto& [id, asset] : sequence->assets)
            if (!asset.file.empty() && listed.insert(asset.file).second)
                now.push_back(QVariantMap{{QStringLiteral("file"), QString::fromStdString(asset.file)},
                                          {QStringLiteral("name"), fileName(asset.file)},
                                          {QStringLiteral("missing"), std::ranges::find(missing_, asset.file) != missing_.end()}});
    if (now == media_) return;
    media_ = std::move(now);
    Q_EMIT mediaChanged();
}

bool Editor::say(const QString& message, bool success) {
    message_ = message;
    Q_EMIT changed();
    return success;
}

void Editor::adopt(ProjectStore store, Session session, const std::filesystem::path& folder) {
    cancelImport();
    store_ = std::move(store);
    session_ = std::move(session);
    folder_ = folder;
    ++project_;
    original_ = {session_->snapshot()->width, session_->snapshot()->height};
    findMissing();
    remember();
    Q_EMIT shapeChanged();
}

namespace {
constexpr qsizetype mostRecent = 10;
QString recentKey() { return QStringLiteral("projects/recent"); }
// Named after the folder without showing it.
QString posterOf(const QString& folder) {
    if (Editor::posters().empty()) return {};
    const QByteArray name = QCryptographicHash::hash(folder.toLower().toUtf8(), QCryptographicHash::Sha256).toHex().left(32);
    return QDir(QString::fromStdWString(Editor::posters().wstring())).filePath(QString::fromLatin1(name) + QStringLiteral(".png"));
}
QString shownFolder(const std::filesystem::path& folder) { return QDir::toNativeSeparators(QDir::cleanPath(QString::fromStdWString(folder.wstring()))); }
} // namespace

QString Editor::name() const {
    return session_ ? QDir(QString::fromStdWString(folder_.wstring())).dirName() : QString();
}

std::filesystem::path& Editor::posters() {
    static std::filesystem::path folder;
    return folder;
}

void Editor::keepPoster(const QImage& image) {
    const QString file = session_ ? posterOf(shownFolder(folder_)) : QString();
    if (file.isEmpty() || !QDir().mkpath(QFileInfo(file).path())) return;
    if (QSaveFile out(file); out.open(QIODevice::WriteOnly) && image.save(&out, "PNG")) out.commit(); // without it, the list shows a symbol
}

void Editor::remember() {
    QSettings settings;
    QStringList folders = settings.value(recentKey()).toStringList();
    const QString own = shownFolder(folder_);
    folders.removeIf([&](const QString& other) { return other.compare(own, Qt::CaseInsensitive) == 0; });
    folders.prepend(own);
    for (const QString& old : folders.mid(mostRecent)) QFile::remove(posterOf(old));
    settings.setValue(recentKey(), folders.mid(0, mostRecent));
    Q_EMIT recentChanged();
}

void Editor::forgetRecent(const QString& folder) {
    QSettings settings;
    QStringList folders = settings.value(recentKey()).toStringList();
    if (!folders.removeAll(folder)) return;
    QFile::remove(posterOf(folder));
    settings.setValue(recentKey(), folders);
    Q_EMIT recentChanged();
}

QVariantList Editor::recent() const {
    QVariantList list;
    const QString own = session_ ? shownFolder(folder_) : QString();
    for (const QString& folder : QSettings().value(recentKey()).toStringList()) {
        const std::filesystem::path place = folder.toStdWString();
        std::error_code error; // a disk that is not there now can come back, so it stays in the settings
        if (folder.compare(own, Qt::CaseInsensitive) == 0 || !isLocal(place) || !place.is_absolute() || !std::filesystem::is_directory(place, error)) continue;
        const QString poster = posterOf(folder);
        list.push_back(QVariantMap{{QStringLiteral("name"), QDir(folder).dirName()}, {QStringLiteral("poster"), QFile::exists(poster) ? QUrl::fromLocalFile(poster) : QUrl()}, {QStringLiteral("folder"), folder}, {QStringLiteral("url"), QUrl::fromLocalFile(folder)}});
    }
    return list;
}

void Editor::findMissing() {
    missing_.clear();
    for (const auto& [id, asset] : session_->snapshot()->assets) {
        if (asset.file.empty() || std::ranges::find(missing_, asset.file) != missing_.end()) continue;
        const auto file = mediaPath(asset);
        if (file.empty() || !files_->exists(file)) missing_.push_back(asset.file);
    }
}

void Editor::checkMedia() {
    if (!session_) return;
    const auto before = missing_;
    findMissing();
    if (missing_ != before) Q_EMIT changed();
}

bool Editor::createProject(const QUrl& folder) {
    auto session = Session::create({30}, 48000);
    if (!session) return say(explain(session.error()), false);
    auto store = ProjectStore::create(files_, path(folder), *session);
    if (!store) return say(explain(store.error()), false);
    adopt(std::move(store).value(), std::move(session).value(), path(folder));
    return say(tr("Project created"), true);
}

bool Editor::isLocal(const std::filesystem::path& file) {
    const std::wstring& text = file.native(); // the generic form merges leading slashes
    const auto slash = [&](std::size_t i) { return i < text.size() && (text[i] == L'/' || text[i] == L'\\'); };
    return !text.empty() && !(slash(0) && slash(1));
}

std::filesystem::path Editor::mediaPath(const Asset& asset) const {
    const std::filesystem::path file = QString::fromStdString(asset.file).toStdWString();
    if (!isLocal(file)) return {};
    return file.is_absolute() ? file : folder_ / file;
}

bool Editor::importMedia(const QList<QUrl>& files) {
    if (!session_ || files.isEmpty()) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    if (importing_) return say(tr("An import is already running"), false);
    std::vector<std::filesystem::path> paths;
    for (const auto& url : files) {
        paths.push_back(path(url));
        if (!url.isLocalFile() || !isLocal(paths.back()))
            return say(tr("Only files on this computer can be imported, not network paths"), false);
    }
    // Subtitles last: a picture sets the frame rate only in an empty edit.
    std::ranges::stable_partition(paths, [](const auto& file) { return !isSubtitles(file); });
    return read(std::move(paths), std::nullopt);
}

bool Editor::addMedia(const QString& file, qint64 frame) {
    if (!session_ || frame < 0) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    if (importing_) return say(tr("An import is already running"), false);
    const std::string name = file.toStdString();
    for (const auto& [id, asset] : session_->snapshot()->assets) {
        if (asset.file.empty() || asset.file != name) continue;
        const auto found = mediaPath(asset);
        if (found.empty() || !files_->exists(found)) return say(tr("%1 is missing").arg(fileName(name)), false);
        return read({found}, frame);
    }
    return false;
}

bool Editor::read(std::vector<std::filesystem::path> paths, std::optional<std::int64_t> frame) {
    importing_ = true;
    importer_ = std::jthread([this, paths, frame, project = project_](std::stop_token stop) {
        MediaProcess media(mediaServices());
        for (std::size_t i = 0; i < paths.size() && !stop.stop_requested(); ++i) {
            std::optional<std::string> words;
            Result<MediaSource> source = Error::DecodeFailed;
            if (isSubtitles(paths[i])) words = files_->read(paths[i], 20u << 20);
            else source = media.inspect(paths[i], stop, importLimits);
            // Runs on the interface thread, or never if the editor is gone.
            QMetaObject::invokeMethod(this, [this, words, source, project, frame, stop, file = paths[i], last = i + 1 == paths.size()] {
                if (project != project_ || stop.stop_requested()) return;
                if (last) importing_ = false;
                if (words) insertSubtitles(file, *words);
                else if (source) insert(file, *source, frame);
                else say(tr("%1: %2").arg(QString::fromStdWString(file.filename().wstring()), explain(source.error())), false);
            }, Qt::QueuedConnection);
        }
    });
    return say(paths.size() == 1 ? tr("Reading %1…").arg(QString::fromStdWString(paths.front().filename().wstring()))
                                 : tr("Reading %1 files…").arg(paths.size()), true);
}

void Editor::cancelImport() {
    if (!importing_) return;
    importer_.request_stop();
    importing_ = false;
    say(tr("Import stopped"), true);
}

std::string Editor::stored(const std::filesystem::path& file) const {
    std::error_code failed;
    auto inside = std::filesystem::relative(file, folder_, failed);
    if (failed || inside.empty() || *inside.begin() == L"..") inside = file;
    return QString::fromStdWString(inside.generic_wstring()).toStdString();
}

QStringList Editor::missing() const {
    QStringList names;
    for (const auto& file : missing_) names.push_back(fileName(file));
    return names;
}

bool Editor::findMedia(const QUrl& folder) { return relink(path(folder), true); }
bool Editor::replaceMedia(const QUrl& file) { return relink(path(file), false); }

bool Editor::relink(const std::filesystem::path& from, bool search) {
    if (!session_ || missing_.empty()) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    if (importing_) return say(tr("An import is already running"), false);
    if (!isLocal(from)) return say(tr("Only files on this computer can be used, not network paths"), false);
    std::vector<std::string> wanted = missing_;
    if (!search) wanted.resize(1);
    importing_ = true;
    importer_ = std::jthread([this, from, search, wanted, sequence = session_->snapshot(), project = project_](std::stop_token stop) {
        std::multimap<QString, std::filesystem::path> places; // by the wanted file name
        if (search) {
            std::error_code failed;
            std::filesystem::recursive_directory_iterator entry(from, std::filesystem::directory_options::skip_permission_denied, failed), end;
            for (; !failed && entry != end && !stop.stop_requested(); entry.increment(failed)) {
                const QString name = QString::fromStdWString(entry->path().filename().wstring());
                for (const auto& file : wanted)
                    if (name.compare(fileName(file), Qt::CaseInsensitive) == 0) places.emplace(QString::fromStdString(file), entry->path());
            }
        } else {
            places.emplace(QString::fromStdString(wanted.front()), from);
        }
        MediaProcess media(mediaServices());
        std::vector<std::pair<std::filesystem::path, std::map<AssetId, int>>> found;
        QStringList unfit;
        for (const auto& file : wanted) {
            const auto [first, last] = places.equal_range(QString::fromStdString(file));
            bool fits = false;
            for (auto place = first; place != last && !fits && !stop.stop_requested(); ++place) {
                const auto source = media.inspect(place->second, stop, importLimits);
                auto streams = source ? replacement(*sequence, file, *source) : std::nullopt;
                if (streams) found.emplace_back(place->second, std::move(*streams));
                fits = streams.has_value();
            }
            if (first != last && !fits) unfit.push_back(QString::fromStdWString(first->second.filename().wstring()));
        }
        QMetaObject::invokeMethod(this, [this, found, unfit, project, stop] {
            if (project != project_ || stop.stop_requested()) return;
            importing_ = false;
            for (const auto& [file, streams] : found)
                for (const auto& [asset, stream] : streams) (void)session_->setSource(asset, stored(file), stream);
            bool kept = true;
            if (!found.empty()) kept = bool(store_->save(*session_));
            checkMedia();
            if (!kept) say(tr("The edit is not saved yet. %1").arg(explain(Error::WriteFailed)), false);
            else if (!unfit.isEmpty()) say(tr("%1 does not fit. It is shorter than the missing file, has no such picture or sound, or cannot be read").arg(unfit.join(QStringLiteral(", "))), false);
            else if (found.empty()) say(tr("No missing file was found there"), false);
            else say(tr("%n media file(s) found", nullptr, static_cast<int>(found.size())), true);
        }, Qt::QueuedConnection);
    });
    return say(tr("Searching…"), true);
}

bool Editor::insert(const std::filesystem::path& file, const MediaSource& source, std::optional<std::int64_t> frame) {
    if (readOnly()) return say(tr("This project is read-only"), false);
    // Everything happens on a copy, so a refused import leaves nothing behind.
    Session next = *session_;
    const auto before = next.snapshot();
    const bool empty = std::ranges::all_of(before->tracks, [](const auto& track) { return track->clips.empty(); });
    if (source.video && empty && !next.canUndo() && !next.canRedo() && source.frameRate >= Rational{1} &&
        source.frameRate <= Rational{240}) {
        Sequence sequence = *before;
        sequence.rate = source.frameRate;
        const auto side = [](int pixels) { return std::clamp((pixels + 1) / 2 * 2, 16, 16384); };
        if (QSize(sequence.width, sequence.height) == original_) { // else a shape was chosen before
            sequence.width = side(source.width);
            sequence.height = side(source.height);
        }
        auto adapted = Session::restore(std::move(sequence), next.revision() + 1, next.nextId());
        if (!adapted) return say(explain(adapted.error()), false);
        next = std::move(adapted).value();
    }
    const Rational rate = next.snapshot()->rate;


    std::int64_t start = frame.value_or(0);
    if (!frame)
        for (const auto& track : before->tracks)
            if (!track->clips.empty()) start = std::max(start, track->clips.back().frames.end);
    std::vector<InsertClip> inserts;
    const auto trackOf = [&](TrackKind kind, const Range& frames) {
        TrackId found;
        for (const auto& track : next.snapshot()->tracks) {
            if (track->kind != kind) continue;
            if (!frame) return track->id;
            const bool room = !track->state.locked && !(kind == TrackKind::Audio && track->state.muted) && std::ranges::none_of(track->clips, [&](const Clip& other) {
                return other.frames.start < frames.end && other.frames.end > frames.start;
            });
            // A picture below another one could stay hidden, so only the top track counts.
            if (room && (kind == TrackKind::Video || !found)) found = track->id;
            else if (!room && kind == TrackKind::Video) found = {};
        }
        return found ? found : next.addTrack(kind);
    };
    // More pictures go above the first one, on the lowest track that nothing hides.
    const auto trackOfPicture = [&](const Range& frames) {
        TrackId found;
        for (const auto& track : next.snapshot()->tracks) {
            if (track->kind != TrackKind::Video) continue;
            const bool room = !track->state.locked && !track->state.muted && std::ranges::none_of(track->clips, [&](const Clip& other) {
                return other.frames.start < frames.end && other.frames.end > frames.start;
            }) && std::ranges::none_of(inserts, [&](const InsertClip& insert) { return insert.track == track->id; });
            if (!room) found = {};
            else if (!found) found = track->id;
        }
        return found ? found : next.addTrack(TrackKind::Video);
    };
    // More sounds wait on muted tracks: often the first one is already the mix of them all.
    const auto trackOfOther = [&](const Range& frames) {
        for (const auto& track : next.snapshot()->tracks)
            if (track->kind == TrackKind::Audio && track->state.muted && !track->state.locked && std::ranges::none_of(track->clips, [&](const Clip& other) {
                    return other.frames.start < frames.end && other.frames.end > frames.start;
                }) && std::ranges::none_of(inserts, [&](const InsertClip& insert) { return insert.track == track->id; }))
                return track->id;
        const TrackId made = next.addTrack(TrackKind::Audio);
        (void)next.setState(made, {.muted = true});
        return made;
    };
    // A file that is used twice is one asset.
    const auto assetOf = [&](const Asset& wanted) -> Result<AssetId> {
        for (const auto& [id, asset] : next.snapshot()->assets)
            if (asset == wanted) return id;
        return next.addAsset(wanted);
    };
    // Both clips count from the same source time, which keeps them in sync.
    const StreamExtent& lead = source.video ? *source.video : *source.audio;
    const LinkId link = (source.audio && source.video) || !source.others.empty() || !source.pictures.empty() ? next.newLink() : LinkId{};
    const auto frames = [&](const Rational& time) { return (time - lead.start) * rate; };
    // A frame counts if its middle is inside the source. Containers round their
    // timestamps, and a strict limit would drop the last picture.
    const auto endOf = [&](const StreamExtent& extent) { return floor(frames(extent.end) + Rational{1, 2}); };
    const auto place = [&](TrackKind kind, const StreamExtent& extent, bool other = false) -> std::optional<Error> {
        // A still picture can be as long as one likes, on both sides.
        const std::int64_t first = source.still ? 0 : std::max<std::int64_t>(0, ceiling(frames(extent.start)));
        const std::int64_t last = source.still ? std::max<std::int64_t>(1, floor(stillLength * rate)) : std::min(endOf(lead), endOf(extent));
        if (last <= first) return !other && (kind == TrackKind::Video || !source.video) ? std::optional(Error::EmptyClip) : std::nullopt;
        const Range where{start + first, start + last};
        const auto asset = assetOf({extent.start, source.still ? extent.end : std::max(extent.end, lead.start + Rational{last} / rate), stored(file), extent.stream});
        if (!asset) return asset.error();
        inserts.push_back({!other ? trackOf(kind, where) : kind == TrackKind::Video ? trackOfPicture(where) : trackOfOther(where), {{}, link, *asset, where,
                                           source.still ? Rational{0} : lead.start + Rational{first} / rate, Rational{1}, false}});
        if (source.still) {
            // A logo keeps its size, and a photo fits on the canvas.
            const Sequence& sequence = *next.snapshot();
            const Rational size = std::max(Rational(source.width, sequence.width), Rational(source.height, sequence.height));
            if (size < Rational{1}) inserts.back().clip.placement.scale = Rational(std::max<std::int64_t>(1, floor(size * Rational{1000} + Rational(1, 2))), 1000);
        }
        return std::nullopt;
    };
    try {
        if (source.video)
            if (const auto error = place(TrackKind::Video, *source.video)) return say(explain(*error), false);
        // Small and in a corner each, as most cameras are over a screen.
        constexpr std::array<std::pair<int, int>, mostPictures - 1> corners{{{1, 1}, {-1, 1}, {1, -1}}};
        for (std::size_t i = 0; i < source.pictures.size(); ++i) {
            const std::size_t placed = inserts.size();
            if (const auto error = place(TrackKind::Video, source.pictures[i], true)) return say(explain(*error), false);
            if (inserts.size() == placed) continue;
            Placement& corner = inserts.back().clip.placement;
            corner.scale = Rational(3, 10);
            corner.x = Rational(32 * corners.at(i).first, 100);
            corner.y = Rational(32 * corners.at(i).second, 100);
        }
        if (source.audio)
            if (const auto error = place(TrackKind::Audio, *source.audio)) return say(explain(*error), false);
        for (const auto& extent : source.others)
            if (const auto error = place(TrackKind::Audio, extent, true)) return say(explain(*error), false);
    } catch (const std::overflow_error&) {
        return say(explain(Error::Overflow), false);
    }
    const auto change = next.apply(next.revision(), inserts);
    if (!change) return say(explain(change.error()), false);
    session_ = std::move(next);
    if (const QSize size(sequence()->width, sequence()->height); size != QSize(before->width, before->height)) {
        original_ = size;
        Q_EMIT shapeChanged();
    }
    if (!finish(change)) return false;
    if (saved())
        say(tr("%1 imported").arg(QString::fromStdWString(file.filename().wstring())) +
                (source.pictures.empty() ? QString() : tr(". %n more picture(s) of it are small on tracks above", nullptr, static_cast<int>(source.pictures.size()))) +
                (source.others.empty() ? QString() : tr(". %n more sound(s) of it are on muted tracks", nullptr, static_cast<int>(source.others.size()))) +
                (source.skippedStreams ? tr(". %n other stream(s) were left out", nullptr, source.skippedStreams) : QString()), true);
    Q_EMIT imported(start);
    return true;
}

bool Editor::createSample(const QUrl& folder) {
    auto session = sample();
    if (!session) return say(explain(session.error()), false);
    auto store = ProjectStore::create(files_, path(folder), *session);
    if (!store) return say(explain(store.error()), false);
    adopt(std::move(store).value(), std::move(session).value(), path(folder));
    return say(tr("Sample project created"), true);
}

bool Editor::openProject(const QUrl& folder) {
    // The current project stays open if the new one fails.
    auto result = ProjectStore::open(files_, path(folder));
    if (!result) return say(explain(result.error()), false);
    auto opened = std::move(result).value();
    adopt(std::move(opened.store), std::move(opened.session), path(folder));
    if (store_->readOnly())
        return say(tr("Damage was found. The last readable version is shown and cannot be edited here"), true);
    if (opened.report.tornTail || opened.report.previousGeneration)
        return say(tr("Recovered after an interrupted save"), true);
    return say(tr("Project opened"), true);
}

bool Editor::finish(const Result<ChangeSet>& result) {
    if (!result) return say(explain(result.error()), false);
    if (const auto stored = store_->record(*session_, *result); !stored)
        return say(tr("The edit is not saved yet. %1").arg(explain(stored.error())), true);
    return say({}, true);
}

bool Editor::apply(const Command& command) {
    if (!session_) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    return finish(session_->apply(session_->revision(), command));
}

bool Editor::addTrack(bool picture) {
    if (!session_) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    session_->addTrack(picture ? TrackKind::Video : TrackKind::Audio);
    if (const auto stored = store_->save(*session_); !stored)
        return say(tr("The edit is not saved yet. %1").arg(explain(stored.error())), true);
    return say({}, true);
}

bool Editor::insertSubtitles(const std::filesystem::path& file, const std::string& content) {
    const QString name = QString::fromStdWString(file.filename().wstring());
    // UTF-8 or UTF-16 with a mark, or else what older Windows programs write.
    const QByteArrayView bytes(content.data(), static_cast<qsizetype>(content.size()));
    QStringDecoder decoder(QStringConverter::encodingForData(bytes).value_or(QStringConverter::Utf8));
    QString words = decoder(bytes);
    if (decoder.hasError()) words = windows1252(bytes);

    int skipped = 0;
    const auto count = insertCues(readSubtitles(words.toStdString()), skipped);
    if (!count) return say(tr("%1: %2").arg(name, message_), false);
    if (!*count) return say(tr("%1 has no subtitles").arg(name), false);
    if (saved())
        say(skipped ? tr("%n subtitle(s) imported from %1. The ones that were too long were left out", nullptr, *count).arg(name)
                    : tr("%n subtitle(s) imported from %1", nullptr, *count).arg(name), true);
    return true;
}

std::optional<int> Editor::addCues(std::span<const Cue> cues) {
    if (!session_) return std::nullopt;
    if (readOnly()) {
        say(tr("This project is read-only"), false);
        return std::nullopt;
    }
    int skipped = 0;
    const auto count = insertCues(cues, skipped);
    if (count && *count && saved()) say(tr("%n subtitle(s) added", nullptr, *count), true);
    return count;
}

std::optional<int> Editor::insertCues(std::span<const Cue> cues, int& skipped) {
    // On a copy, so that a refusal leaves no empty track behind.
    Session next = *session_;
    const Rational rate = next.snapshot()->rate;
    const TrackId track = next.addTrack(TrackKind::Video);
    const AssetId asset = ownAsset(next);
    std::vector<InsertClip> inserts;
    skipped = 0;
    for (Caption& caption : captions(cues, rate)) {
        if (caption.text.size() > 10'000) {
            ++skipped;
            continue;
        }
        Clip clip{{}, {}, asset, caption.frames, Rational{0}, Rational{1}, false};
        clip.text = {std::move(caption.text), Rational(11, 200), 0xffffff, true};
        clip.placement.y = Rational(19, 50); // near the lower edge
        inserts.push_back({track, std::move(clip)});
    }
    if (inserts.empty()) return 0;
    const std::int64_t first = inserts.front().clip.frames.start;
    const auto change = next.apply(next.revision(), inserts);
    if (!change) {
        say(explain(change.error()), false);
        return std::nullopt;
    }
    session_ = std::move(next);
    if (!finish(change)) return std::nullopt;
    Q_EMIT imported(first);
    return static_cast<int>(inserts.size());
}

std::filesystem::path Editor::looks() const { return folder_ / "looks"; }

std::optional<std::string> Editor::addLook(const QUrl& url) {
    if (!session_) return std::nullopt;
    const std::filesystem::path file = path(url);
    const QString name = QString::fromStdWString(file.filename().wstring());
    const auto content = url.isLocalFile() && isLocal(file) ? files_->read(file, largestCube) : std::nullopt;
    if (!content || !readCube(*content)) {
        say(tr("%1 is not a look that can be read. Choose a .cube file").arg(name), false);
        return std::nullopt;
    }
    std::error_code error;
    std::filesystem::create_directories(looks(), error);
    QString base = QFileInfo(name).completeBaseName().left(60);
    if (base.isEmpty() || base.startsWith(u'.')) base = QStringLiteral("Look");
    for (int number = 1; number < 1000; ++number) {
        const QString kept = (number == 1 ? base : QStringLiteral("%1 %2").arg(base).arg(number)) + QStringLiteral(".cube");
        const std::filesystem::path place = looks() / kept.toStdWString();
        if (files_->exists(place)) {
            if (files_->read(place, largestCube) == content) return kept.toStdString();
            continue;
        }
        std::filesystem::path partial = place;
        partial += ".librestory-partial";
        if (files_->write(partial, *content) && files_->replace(partial, place)) return kept.toStdString();
        files_->remove(partial);
        break;
    }
    say(explain(Error::WriteFailed), false);
    return std::nullopt;
}

bool Editor::exportSubtitles(const QUrl& url) {
    if (!session_) return false;
    const std::filesystem::path file = path(url);
    if (!url.isLocalFile() || !isLocal(file) || !file.is_absolute() || !isSubtitles(file))
        return say(tr("Choose a file on this computer that ends in .srt"), false);
    const auto written = cues(*session_->snapshot());
    if (written.empty()) return say(tr("This edit shows no text"), false);
    std::filesystem::path partial = file;
    partial += ".librestory-partial";
    const QString name = QString::fromStdWString(file.filename().wstring());
    if (!files_->write(partial, writeSubtitles(written)) || !files_->replace(partial, file)) {
        files_->remove(partial);
        return say(tr("%1 could not be written. It may be open in another program, or the disk may be full").arg(name), false);
    }
    return say(tr("%n subtitle(s) exported to %1", nullptr, static_cast<int>(written.size())).arg(name), true);
}

std::optional<ClipId> Editor::addText(std::int64_t frame, const QString& content) {
    Clip clip;
    clip.text.content = content.toStdString();
    return addAbove(frame, clip);
}

std::optional<ClipId> Editor::addCover(std::int64_t frame) {
    Clip clip;
    clip.cover = {Rational(3, 10), Rational(1, 5), Rational(1, 20)};
    return addAbove(frame, clip);
}

std::optional<ClipId> Editor::addAbove(std::int64_t frame, Clip clip) {
    if (!session_) return std::nullopt;
    if (readOnly()) {
        say(tr("This project is read-only"), false);
        return std::nullopt;
    }
    // On a copy, so that a refusal leaves no empty track behind.
    Session next = *session_;
    const auto before = next.snapshot();
    const Range frames{frame, frame + std::max<std::int64_t>(1, floor(before->rate * Rational{5}))};
    // The top track, if there is room.
    TrackId track;
    for (const auto& candidate : before->tracks)
        if (candidate->kind == TrackKind::Video)
            track = !candidate->state.locked && std::ranges::none_of(candidate->clips, [&](const Clip& other) {
                return other.frames.start < frames.end && other.frames.end > frames.start;
            }) ? candidate->id : TrackId{};
    if (!track) track = next.addTrack(TrackKind::Video);
    clip.asset = ownAsset(next);
    clip.frames = frames;
    const auto change = next.apply(next.revision(), std::vector<InsertClip>{{track, clip}});
    if (!change) {
        say(explain(change.error()), false);
        return std::nullopt;
    }
    session_ = std::move(next);
    finish(change);
    return change->clips.front().after->id;
}

std::vector<ClipId> Editor::paste(const std::vector<std::pair<TrackId, Clip>>& copies, std::int64_t frame) {
    if (!session_ || copies.empty()) return {};
    if (readOnly()) {
        say(tr("This project is read-only"), false);
        return {};
    }
    const std::int64_t delta = frame - std::ranges::min(copies, {}, [](const auto& copy) { return copy.second.frames.start; }).second.frames.start;
    // On a copy, so that a refusal leaves no empty track behind.
    Session next = *session_;
    std::vector<InsertClip> inserts;
    std::map<std::uint64_t, LinkId> links;
    std::set<std::uint64_t> used;
    std::size_t lowest = 0; // for the next pictures
    const auto before = next.snapshot();
    for (std::size_t own = 0; own < before->tracks.size(); ++own) {
        const Track& from = *before->tracks[own];
        std::vector<Clip> clips;
        for (const auto& [track, clip] : copies)
            if (track == from.id) clips.push_back(clip);
        if (clips.empty()) continue;
        std::ranges::sort(clips, {}, [](const Clip& clip) { return clip.frames.start; });
        for (std::size_t i = 0; i < clips.size(); ++i) {
            Clip& clip = clips[i];
            if (i == 0 || clips[i - 1].frames.end != clip.frames.start + delta) clip.levels.crossfade = 0; // with a clip that is not there
            clip.frames = {clip.frames.start + delta, clip.frames.end + delta};
            if (!clip.link) continue;
            auto& link = links[clip.link.value];
            if (!link) link = next.newLink();
            clip.link = link;
        }
        const std::size_t count = next.snapshot()->tracks.size();
        const auto fits = [&](std::size_t index) {
            if (index >= count) return false;
            const Track& track = *next.snapshot()->tracks[index];
            if (track.kind != from.kind || track.state.locked || track.state.muted != from.state.muted || used.contains(track.id.value)) return false;
            return std::ranges::none_of(track.clips, [&](const Clip& other) {
                return std::ranges::any_of(clips, [&](const Clip& clip) { return other.frames.start < clip.frames.end && other.frames.end > clip.frames.start; });
            });
        };
        const bool picture = from.kind == TrackKind::Video;
        std::size_t place = std::max(own, picture ? lowest : 0);
        if (!fits(place)) {
            place = picture ? place + 1 : 0;
            while (place < count && !fits(place)) ++place;
        }
        TrackId track;
        if (place < count) {
            track = next.snapshot()->tracks[place]->id;
        } else {
            track = next.addTrack(from.kind);
            (void)next.setState(track, {.muted = from.state.muted}); // what was silent stays silent
        }
        used.insert(track.value);
        if (picture) lowest = place + 1;
        for (const Clip& clip : clips) inserts.push_back({track, clip});
    }
    const auto change = next.apply(next.revision(), inserts);
    if (!change) {
        say(explain(change.error()), false);
        return {};
    }
    session_ = std::move(next);
    finish(change);
    std::vector<ClipId> made;
    for (const ClipChange& one : change->clips) made.push_back(one.after->id);
    return made;
}

bool Editor::setState(TrackId track, TrackState state) {
    if (!session_) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    if (const auto set = session_->setState(track, state); !set) return say(explain(set.error()), false);
    if (const auto stored = store_->save(*session_); !stored)
        return say(tr("The edit is not saved yet. %1").arg(explain(stored.error())), true);
    return say({}, true);
}

bool Editor::setMarker(std::int64_t frame, const std::optional<QString>& name) {
    if (!session_) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    if (const auto set = session_->setMarker(frame, name ? std::optional(name->toStdString()) : std::nullopt); !set) return say(explain(set.error()), false);
    if (const auto stored = store_->save(*session_); !stored)
        return say(tr("The edit is not saved yet. %1").arg(explain(stored.error())), true);
    return say({}, true);
}

namespace {

constexpr std::array<QSize, 4> usualShapes{QSize{16, 9}, QSize{9, 16}, QSize{1, 1}, QSize{4, 5}};

}

std::vector<QSize> Editor::sizes() const {
    const auto now = sequence();
    if (!now) return {};
    const int side = std::min(now->width, now->height);
    const auto even = [](double pixels) { return static_cast<int>(std::lround(pixels / 2)) * 2; };
    std::vector<QSize> result;
    for (const QSize& shape : usualShapes) {
        const double part = static_cast<double>(side) / std::min(shape.width(), shape.height());
        result.emplace_back(even(shape.width() * part), even(shape.height() * part));
    }
    if (std::ranges::find(result, original_) == result.end()) result.push_back(original_);
    return result;
}

QStringList Editor::shapes() const {
    QStringList names{tr("Wide 16:9"), tr("Vertical 9:16"), tr("Square 1:1"), tr("Portrait 4:5")};
    if (const auto all = sizes(); static_cast<qsizetype>(all.size()) > names.size()) names.push_back(tr("Original %1 x %2").arg(original_.width()).arg(original_.height()));
    return names;
}

int Editor::shape() const {
    const auto now = sequence();
    const auto all = sizes();
    return now ? static_cast<int>(std::ranges::find(all, QSize(now->width, now->height)) - all.begin()) : -1;
}

bool Editor::setShape(int position) {
    const auto all = sizes();
    if (position < 0 || position >= static_cast<int>(all.size()) || position == shape()) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    const QSize size = all[static_cast<std::size_t>(position)];
    if (const auto set = session_->setCanvas(size.width(), size.height()); !set) return say(explain(set.error()), false);
    Q_EMIT shapeChanged();
    if (const auto stored = store_->save(*session_); !stored)
        return say(tr("The edit is not saved yet. %1").arg(explain(stored.error())), true);
    return say(tr("The picture is now %1 x %2").arg(size.width()).arg(size.height()), true);
}

bool Editor::undo() { return canUndo() && finish(session_->undo(session_->revision())); }
bool Editor::redo() { return canRedo() && finish(session_->redo(session_->revision())); }

bool Editor::save() {
    if (!session_) return false;
    if (const auto stored = store_->save(*session_); !stored) return say(explain(stored.error()), false);
    return say(tr("Saved"), true);
}

} // namespace librestory
