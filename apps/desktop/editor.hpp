// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QObject>
#include <QStringList>
#include <QSize>
#include <QUrl>
#include <QVariantList>
#include <optional>
#include <span>
#include <thread>

#include "core/edit/subtitles.hpp"
#include "core/project/store.hpp"
#include "engine/media/media.hpp"

namespace librestory {

// Connects the interface to one open project. Every edit goes through apply(),
// which stores it before returning.
// ponytail: storing runs on the interface thread. Move it to a worker when a
// slow disk shows up in frame times.
class Editor : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(bool readOnly READ readOnly NOTIFY changed)
    Q_PROPERTY(bool importing READ importing NOTIFY changed)
    Q_PROPERTY(bool saved READ saved NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    // Names of the media files of the project that are not where they were.
    Q_PROPERTY(QStringList missing READ missing NOTIFY changed)
    // The media files of the project, in the order of their import, also those that no
    // clip uses now: file as stored, name, missing.
    Q_PROPERTY(QVariantList media READ media NOTIFY mediaChanged)
    // Names of the picture shapes that the edit can have, and the position of its own.
    Q_PROPERTY(QStringList shapes READ shapes NOTIFY shapeChanged)
    Q_PROPERTY(int shape READ shape NOTIFY shapeChanged)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    // Name of the project folder, or nothing.
    Q_PROPERTY(QString name READ name NOTIFY changed)
    // The projects that were opened last and are still there, without the open one: name,
    // folder and url. Kept in the settings of the user.
    Q_PROPERTY(QVariantList recent READ recent NOTIFY recentChanged)

public:
    explicit Editor(std::shared_ptr<Files>, QObject* parent = nullptr);

    bool isOpen() const { return session_.has_value(); }
    bool readOnly() const { return store_ && store_->readOnly(); }
    bool saved() const { return session_ && store_ && store_->storedRevision() == session_->revision(); }
    // Where a small picture of each recent project is kept. Empty for none.
    static std::filesystem::path& posters();
    void keepPoster(const QImage&);
    std::uint64_t revision() const { return session_ ? session_->revision() : 0; }
    bool canUndo() const { return session_ && !readOnly() && session_->canUndo(); }
    bool canRedo() const { return session_ && !readOnly() && session_->canRedo(); }
    QStringList missing() const;
    QVariantList media() const { return media_; }
    QString message() const { return message_; }
    QString name() const;
    QVariantList recent() const;
    // Takes it off the list. The project stays.
    Q_INVOKABLE void forgetRecent(const QString& folder);
    // Null while no project is open.
    std::shared_ptr<const Sequence> sequence() const { return session_ ? session_->snapshot() : nullptr; }

    bool apply(const Command&);
    bool importing() const { return importing_; }
    // Changes each time another project is opened.
    std::uint64_t project() const { return project_; }
    // Where the file of an asset is now. Empty if it has none, or if it is on a
    // network path: a project from someone else must not contact a server.
    std::filesystem::path mediaPath(const Asset&) const;
    // Letter drives and relative paths. Not server shares or device paths.
    static bool isLocal(const std::filesystem::path&);
    const std::shared_ptr<Files>& files() const { return files_; }

    // Explains why nothing changed.
    Q_INVOKABLE void tell(const QString& message) { say(message, false); }
    // Both refuse a folder that already has a project.
    Q_INVOKABLE bool createProject(const QUrl& folder);
    Q_INVOKABLE bool createSample(const QUrl& folder);
    Q_INVOKABLE bool openProject(const QUrl& folder);
    // Reads the files in the background, then adds each one after the last clip.
    // The first picture of an empty project sets its frame rate, and its canvas
    // unless a shape was chosen.
    // Subtitles (.srt) become texts on a new track, at their own times.
    Q_INVOKABLE bool importMedia(const QList<QUrl>& files);
    // Reads a file of the project again and adds it at a frame, on the top picture
    // track and a sound track with room there, or on new ones.
    Q_INVOKABLE bool addMedia(const QString& file, qint64 frame);
    Q_INVOKABLE void cancelImport();
    // Looks again whether the files are there.
    Q_INVOKABLE void checkMedia();
    // Searches a folder and those inside it for the missing files, by name. A file
    // is taken only if it has what the edit needs. Cannot be undone.
    Q_INVOKABLE bool findMedia(const QUrl& folder);
    // Takes this file for the first missing one, whatever its name.
    Q_INVOKABLE bool replaceMedia(const QUrl& file);
    // A new picture track goes above the others. Adding a track cannot be undone.
    Q_INVOKABLE bool addTrack(bool picture);
    // Five seconds of text from a frame on, above everything else.
    std::optional<ClipId> addText(std::int64_t frame, const QString& content);
    // Five seconds of a blurred rectangle in the middle, above everything else.
    std::optional<ClipId> addCover(std::int64_t frame);
    // Adds copies of clips, the first of which starts at a frame. Those of a track stay
    // together, on their own track if there is room and otherwise on another one, so
    // nothing is replaced. Pictures keep their order. Returns the new clips.
    std::vector<ClipId> paste(const std::vector<std::pair<TrackId, Clip>>&, std::int64_t frame);
    // Adds, renames or, without a name, removes. Cannot be undone.
    bool setMarker(std::int64_t frame, const std::optional<QString>& name);
    QStringList shapes() const;
    int shape() const;
    // The shorter side keeps its length, and so every clip its place. Cannot be undone, but
    // the shape that the edit had when it was opened stays in the list.
    Q_INVOKABLE bool setShape(int position);
    // Where the project keeps its looks.
    std::filesystem::path looks() const;
    // Copies a .cube file there and returns its name. A file with the same content is not
    // copied again, and none is replaced. Nothing if it is no such file.
    std::optional<std::string> addLook(const QUrl& file);
    // Texts near the lower edge on a new track. How many, or nothing if it was refused.
    std::optional<int> addCues(std::span<const Cue>);
    // Every text that is shown, as an .srt file. Replaces the file.
    Q_INVOKABLE bool exportSubtitles(const QUrl& file);
    // Cannot be undone either.
    bool setState(TrackId, TrackState);
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool redo();
    Q_INVOKABLE bool save();

Q_SIGNALS:
    void changed();
    void mediaChanged();
    void shapeChanged();
    void recentChanged();
    void imported(qint64 frame); // where the new clip starts

private:
    std::vector<QSize> sizes() const; // of the shapes
    std::optional<ClipId> addAbove(std::int64_t frame, Clip);
    void adopt(ProjectStore, Session, const std::filesystem::path& folder);
    void findMissing();
    std::string stored(const std::filesystem::path& file) const;
    bool relink(const std::filesystem::path& from, bool search);
    bool read(std::vector<std::filesystem::path>, std::optional<std::int64_t> frame);
    // After the last clip, or at a frame.
    bool insert(const std::filesystem::path& file, const MediaSource&, std::optional<std::int64_t> frame);
    void listMedia();
    void remember();
    bool insertSubtitles(const std::filesystem::path& file, const std::string& content);
    // Nothing if they were refused, and otherwise those that were too long.
    std::optional<int> insertCues(std::span<const Cue>, int& skipped);
    bool finish(const Result<ChangeSet>&);
    bool say(const QString& message, bool success);

    std::shared_ptr<Files> files_;
    std::optional<Session> session_;
    std::optional<ProjectStore> store_;
    QString message_;
    QSize original_; // of the picture, when the project was opened or its first video imported
    std::filesystem::path folder_;
    std::uint64_t project_ = 0;
    std::vector<std::string> missing_; // as stored in the project
    QVariantList media_;
    bool importing_ = false;
    std::jthread importer_; // last, so that it stops first
};

} // namespace librestory
