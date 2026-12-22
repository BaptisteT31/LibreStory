// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QObject>
#include <QUrl>
#include <optional>

#include "core/project/store.hpp"

namespace librestory {

// Connects the interface to one open project. Every edit goes through apply(),
// which stores it before returning.
// ponytail: storing runs on the interface thread. Move it to a worker when a
// slow disk shows up in frame times.
class Editor : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(bool readOnly READ readOnly NOTIFY changed)
    Q_PROPERTY(bool saved READ saved NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    explicit Editor(std::shared_ptr<Files>, QObject* parent = nullptr);

    bool isOpen() const { return session_.has_value(); }
    bool readOnly() const { return store_ && store_->readOnly(); }
    bool saved() const { return session_ && store_ && store_->storedRevision() == session_->revision(); }
    bool canUndo() const { return session_ && !readOnly() && session_->canUndo(); }
    bool canRedo() const { return session_ && !readOnly() && session_->canRedo(); }
    QString message() const { return message_; }
    // Null while no project is open.
    std::shared_ptr<const Sequence> sequence() const { return session_ ? session_->snapshot() : nullptr; }

    bool apply(const Command&);
    // An empty project folder is needed. Media import does not exist yet, so the
    // sample is the only way to get clips.
    Q_INVOKABLE bool createSample(const QUrl& folder);
    Q_INVOKABLE bool openProject(const QUrl& folder);
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool redo();
    Q_INVOKABLE bool save();

Q_SIGNALS:
    void changed();

private:
    bool finish(const Result<ChangeSet>&);
    bool say(const QString& message, bool success);

    std::shared_ptr<Files> files_;
    std::optional<Session> session_;
    std::optional<ProjectStore> store_;
    QString message_;
};

} // namespace librestory
