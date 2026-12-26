// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <optional>

#include "apps/desktop/editor.hpp"
#include "core/edit/subtitles.hpp"
#include "core/runtime/service.hpp"
#include "platform/windows/activity.hpp"

namespace librestory {

// The speech process of the editor, and how it starts. Tests replace both before the first use.
std::filesystem::path& speechProgram();
Services& speechServices();

// Writes what is said in the edit as subtitles, on this computer and in the background.
// The model for it is a large file that the person gets once.
class Speech : public QObject {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    // Whether the program and the processor can do it, and whether the model is there.
    Q_PROPERTY(bool able READ able CONSTANT)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(QString model READ modelName CONSTANT)
    Q_PROPERTY(QUrl page READ page CONSTANT)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(double share READ share NOTIFY changed) // that is done, from 0 to 1
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    // The file that is used, and where the person finds it.
    struct Model {
        QString name;
        QByteArray sha256; // as hexadecimal digits
        QUrl page;
        std::filesystem::path folder; // where useModel() puts it
    };
    static Model& wanted();

    explicit Speech(QObject* parent = nullptr) : QObject(parent) {}

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    static bool able();
    bool ready() const { return !modelFile().empty(); }
    static QString modelName() { return wanted().name; }
    static QUrl page() { return wanted().page; }
    bool running() const { return running_; }
    double share() const { return share_; }
    QString message() const { return message_; }

    // Checks a downloaded file and keeps a copy.
    Q_INVOKABLE bool useModel(const QUrl& file);
    // Hears the frames [first, end), or until the end of the edit if that is negative, as
    // they sound now but without the music that gives way to a voice. The subtitles
    // go on a new track.
    Q_INVOKABLE bool start(qint64 first = 0, qint64 end = -1);
    Q_INVOKABLE void cancel();

Q_SIGNALS:
    void editorChanged();
    void changed();
    void finished(); // and the subtitles are in the edit

private:
    struct Job {
        std::shared_ptr<const Sequence> sequence;
        std::map<AssetId, std::filesystem::path> paths;
        std::filesystem::path model;
        Range frames;
        std::uint64_t number = 0;
    };
    // An empty path without a model.
    static std::filesystem::path modelFile();
    // Why it failed, or nothing.
    std::optional<QString> hear(const Job&, std::vector<Cue>&, std::stop_token);
    std::optional<QString> copy(const std::filesystem::path& from, std::uint64_t number, std::stop_token);
    void tell(std::uint64_t number, double share);
    // Calls it on the interface thread, unless the work was cancelled since.
    void later(std::uint64_t number, std::function<void()>);
    void begin();
    bool stopped(const QString& message);

    Editor* editor_ = nullptr;
    bool running_ = false;
    double share_ = 0;
    QString message_;
    std::optional<LongWork> work_; // while it is running
    std::uint64_t number_ = 0;
    std::jthread worker_; // last, so that it stops first
};

} // namespace librestory
