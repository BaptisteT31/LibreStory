// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QDeadlineTimer>
#include <QSize>
#include <QUrl>
#include <atomic>
#include <deque>
#include <optional>

#include "apps/desktop/editor.hpp"
#include "platform/windows/activity.hpp"

namespace librestory {

class Renderer;
struct Image;

// Writes the whole sequence to a video file, in the background and as it was
// when the export was started. Several are written one after the other. The file appears under its name only when it is
// complete, so a stopped or failed export never damages an earlier one.
// ponytail: encodes inside the editor. The pictures are our own, but a broken
// GPU driver could close the window. Edits are stored, so nothing would be lost.
class Exporter : public QObject {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(int waiting READ waiting NOTIFY changed)

public:
    explicit Exporter(QObject* parent = nullptr) : QObject(parent) {}

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    bool running() const { return running_; }
    // Progress or the result. Empty after the next edit.
    QString message() const { return message_; }
    // Whether everything since the last pause was exported.
    bool succeeded() const { return !running_ && done_ > 0 && problems_.isEmpty(); }
    int waiting() const { return static_cast<int>(waiting_.size()); }

    // The extension chooses the format: .mp4 for sharing, .mkv without loss, .wav for
    // the sound alone with 24 bits, .png for the picture of the first frame.
    // Replaces an existing file, but never one that the project uses.
    // The side is the shorter one of the picture in pixels, or 0 for the canvas.
    // The quality multiplies the usual bit rate of an .mp4. The frames are
    // half-open, and a negative end means the end of the edit. The loudness of the
    // file is from -40 to -5 LUFS, or 0 to leave the mix as it is.
    Q_INVOKABLE bool start(const QUrl& file, int side = 0, double quality = 1, qint64 first = 0, qint64 end = -1, double loudness = 0);
    // Size of the .mp4 that start() would write, in bytes. Simple pictures take
    // much less, pure noise can take more. 0 without an edit.
    Q_INVOKABLE double estimate(int side, double quality, qint64 first, qint64 end) const;
    // Shorter side of the canvas, or 0.
    Q_INVOKABLE int canvasSide() const;
    // Stops the running export and forgets those that wait.
    Q_INVOKABLE void cancel();
    // What is done and, once that can be told, how long the rest takes. The share is from
    // 0 to 1, and the time since the start in seconds.
    static QString progress(double share, double elapsed);

Q_SIGNALS:
    void editorChanged();
    void changed();

private:
    struct Job {
        std::shared_ptr<const Sequence> sequence;
        std::map<AssetId, std::filesystem::path> paths;
        std::filesystem::path looks;
        std::filesystem::path file, partial;
        Range frames;
        QSize size;
        std::int64_t bitRate = 0;
        bool lossless = false;
        bool sound = false; // and no picture
        bool picture = false; // a single one, and no sound
        double loudness = 0; // see start()
        double gain = 1;     // that gives it, set by measure()
        std::shared_ptr<Files> files;
        std::uint64_t number = 0;
    };
    void work(Job, std::stop_token);
    // Mixes the sound once to find the gain. Why it failed, or nothing.
    std::optional<QString> measure(Job&, std::stop_token);
    // Why it failed, or nothing.
    std::optional<QString> write(const Job&, bool hardware, bool& encoderFailed, std::optional<double>& loudness, std::stop_token);
    std::optional<QString> writeSound(const Job&, std::optional<double>& loudness, std::stop_token);
    struct Made {
        std::shared_ptr<const Image> image; // null where nothing is shown
        QString problem;
    };
    static Made compose(Renderer&, const Job&, std::int64_t frame, std::stop_token);
    std::optional<QString> writePicture(const Job&, std::stop_token);
    void report(const Job&, bool finished, bool success, const QString&);
    bool refuse(const QString&);
    void launch(Job);

    Editor* editor_ = nullptr;
    bool running_ = false;
    QString message_;
    QDeadlineTimer refusal_; // stays readable until then, although an export goes on
    std::deque<Job> waiting_;
    std::filesystem::path current_; // the file that is being written
    int done_ = 0;                  // since nothing was running, and what went wrong
    QStringList problems_;
    std::optional<LongWork> work_; // while it is running
    std::uint64_t number_ = 0; // of the newest export, so that older ones stay silent
    std::jthread worker_;      // last, so that it stops first
};

} // namespace librestory
