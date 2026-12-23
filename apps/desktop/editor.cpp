// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/editor.hpp"

#include "apps/desktop/media_service.hpp"

#include <algorithm>

namespace librestory {
namespace {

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

// ponytail: opening reads every packet, so a huge recording can take minutes.
constexpr ReadLimits importLimits{.open = std::chrono::minutes{30}};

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

Editor::Editor(std::shared_ptr<Files> files, QObject* parent) : QObject(parent), files_(std::move(files)) {}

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
    importing_ = true;
    importer_ = std::jthread([this, paths, project = project_](std::stop_token stop) {
        MediaProcess media(mediaServices());
        for (std::size_t i = 0; i < paths.size() && !stop.stop_requested(); ++i) {
            auto source = media.inspect(paths[i], stop, importLimits);
            // Runs on the interface thread, or never if the editor is gone.
            QMetaObject::invokeMethod(this, [this, source, project, stop, file = paths[i], last = i + 1 == paths.size()] {
                if (project != project_ || stop.stop_requested()) return;
                if (last) importing_ = false;
                if (source) insert(file, *source);
                else say(tr("%1: %2").arg(QString::fromStdWString(file.filename().wstring()), explain(source.error())), false);
            }, Qt::QueuedConnection);
        }
    });
    return say(files.size() == 1 ? tr("Reading %1…").arg(files.front().fileName())
                                 : tr("Reading %1 files…").arg(files.size()), true);
}

void Editor::cancelImport() {
    if (!importing_) return;
    importer_.request_stop();
    importing_ = false;
    say(tr("Import stopped"), true);
}

bool Editor::insert(const std::filesystem::path& file, const MediaSource& source) {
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
        sequence.width = side(source.width);
        sequence.height = side(source.height);
        auto adapted = Session::restore(std::move(sequence), next.revision() + 1, next.nextId());
        if (!adapted) return say(explain(adapted.error()), false);
        next = std::move(adapted).value();
    }
    const Rational rate = next.snapshot()->rate;

    std::error_code failed;
    auto stored = std::filesystem::relative(file, folder_, failed);
    if (failed || stored.empty() || *stored.begin() == L"..") stored = file;
    const QString text = QString::fromStdWString(stored.generic_wstring());

    std::int64_t start = 0;
    for (const auto& track : before->tracks)
        if (!track->clips.empty()) start = std::max(start, track->clips.back().frames.end);
    const auto trackOf = [&](TrackKind kind) {
        for (const auto& track : next.snapshot()->tracks)
            if (track->kind == kind) return track->id;
        return next.addTrack(kind);
    };
    // Both clips count from the same source time, which keeps them in sync.
    const StreamExtent& lead = source.video ? *source.video : *source.audio;
    const LinkId link = source.video && source.audio ? next.newLink() : LinkId{};
    const auto frames = [&](const Rational& time) { return (time - lead.start) * rate; };
    // A frame counts if its middle is inside the source. Containers round their
    // timestamps, and a strict limit would drop the last picture.
    const auto endOf = [&](const StreamExtent& extent) { return floor(frames(extent.end) + Rational{1, 2}); };
    std::vector<InsertClip> inserts;
    const auto place = [&](TrackKind kind, const StreamExtent& extent) -> std::optional<Error> {
        const std::int64_t first = std::max<std::int64_t>(0, ceiling(frames(extent.start)));
        const std::int64_t last = std::min(endOf(lead), endOf(extent));
        if (last <= first) return kind == TrackKind::Video || !source.video ? std::optional(Error::EmptyClip) : std::nullopt;
        const auto asset = next.addAsset({extent.start, std::max(extent.end, lead.start + Rational{last} / rate), text.toStdString(), extent.stream});
        if (!asset) return asset.error();
        inserts.push_back({trackOf(kind), {{}, link, *asset, {start + first, start + last},
                                           lead.start + Rational{first} / rate, Rational{1}, false}});
        return std::nullopt;
    };
    try {
        if (source.video)
            if (const auto error = place(TrackKind::Video, *source.video)) return say(explain(*error), false);
        if (source.audio)
            if (const auto error = place(TrackKind::Audio, *source.audio)) return say(explain(*error), false);
    } catch (const std::overflow_error&) {
        return say(explain(Error::Overflow), false);
    }
    const auto change = next.apply(next.revision(), inserts);
    if (!change) return say(explain(change.error()), false);
    session_ = std::move(next);
    if (!finish(change)) return false;
    if (saved())
        say(source.skippedStreams ? tr("%1 imported. %n other stream(s) were left out", nullptr, source.skippedStreams)
                                        .arg(QString::fromStdWString(file.filename().wstring()))
                                  : tr("%1 imported").arg(QString::fromStdWString(file.filename().wstring())), true);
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

std::optional<ClipId> Editor::addText(std::int64_t frame, const QString& content) {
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
            track = !candidate->state.locked && std::ranges::none_of(candidate->clips, [&](const Clip& clip) {
                return clip.frames.start < frames.end && clip.frames.end > frames.start;
            }) ? candidate->id : TrackId{};
    if (!track) track = next.addTrack(TrackKind::Video);
    // All texts share one asset. It is long enough to extend them on both sides.
    const Asset endless{Rational{-100'000}, Rational{100'000}};
    AssetId asset;
    for (const auto& [id, known] : before->assets)
        if (known == endless) asset = id;
    if (!asset) asset = *next.addAsset(endless);
    Clip clip{{}, {}, asset, frames, Rational{0}, Rational{1}, false};
    clip.text.content = content.toStdString();
    const auto change = next.apply(next.revision(), std::vector<InsertClip>{{track, clip}});
    if (!change) {
        say(explain(change.error()), false);
        return std::nullopt;
    }
    session_ = std::move(next);
    finish(change);
    return change->clips.front().after->id;
}

bool Editor::setState(TrackId track, TrackState state) {
    if (!session_) return false;
    if (readOnly()) return say(tr("This project is read-only"), false);
    if (const auto set = session_->setState(track, state); !set) return say(explain(set.error()), false);
    if (const auto stored = store_->save(*session_); !stored)
        return say(tr("The edit is not saved yet. %1").arg(explain(stored.error())), true);
    return say({}, true);
}

bool Editor::undo() { return canUndo() && finish(session_->undo(session_->revision())); }
bool Editor::redo() { return canRedo() && finish(session_->redo(session_->revision())); }

bool Editor::save() {
    if (!session_) return false;
    if (const auto stored = store_->save(*session_); !stored) return say(explain(stored.error()), false);
    return say(tr("Saved"), true);
}

} // namespace librestory
