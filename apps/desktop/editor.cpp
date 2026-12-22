// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/editor.hpp"

namespace librestory {
namespace {

QString explain(Error error) {
    switch (error) {
    case Error::Overlap: return Editor::tr("Another clip is in the way");
    case Error::BeforeStart: return Editor::tr("A clip cannot start before zero");
    case Error::OutsideSource: return Editor::tr("The source has no more material there");
    case Error::EmptyClip: return Editor::tr("A clip needs at least one frame");
    case Error::NoEditPoint: return Editor::tr("There is nothing to cut at this position");
    case Error::LockedTrack: return Editor::tr("A linked clip is on a locked track");
    case Error::AlreadyExists: return Editor::tr("This folder already contains a project");
    case Error::NotFound: return Editor::tr("This folder contains no project");
    case Error::InUse: return Editor::tr("The project is open in another window, or the folder cannot be written");
    case Error::WriteFailed: return Editor::tr("Could not write to the disk");
    case Error::Damaged: return Editor::tr("The project is damaged and could not be recovered. Nothing was changed");
    case Error::NewerVersion: return Editor::tr("The project was made with a newer version. Nothing was changed");
    default: return Editor::tr("The edit was refused: %1").arg(QString::fromUtf8(name(error).data()));
    }
}

std::filesystem::path path(const QUrl& folder) { return folder.toLocalFile().toStdWString(); }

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

bool Editor::createSample(const QUrl& folder) {
    auto session = sample();
    if (!session) return say(explain(session.error()), false);
    auto store = ProjectStore::create(files_, path(folder), *session);
    if (!store) return say(explain(store.error()), false);
    store_ = std::move(store).value();
    session_ = std::move(session).value();
    return say(tr("Sample project created"), true);
}

bool Editor::openProject(const QUrl& folder) {
    // The current project stays open if the new one fails.
    auto result = ProjectStore::open(files_, path(folder));
    if (!result) return say(explain(result.error()), false);
    auto opened = std::move(result).value();
    store_ = std::move(opened.store);
    session_ = std::move(opened.session);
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

bool Editor::undo() { return canUndo() && finish(session_->undo(session_->revision())); }
bool Editor::redo() { return canRedo() && finish(session_->redo(session_->revision())); }

bool Editor::save() {
    if (!session_) return false;
    if (const auto stored = store_->save(*session_); !stored) return say(explain(stored.error()), false);
    return say(tr("Saved"), true);
}

} // namespace librestory
