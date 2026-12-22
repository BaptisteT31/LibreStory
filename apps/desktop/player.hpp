// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QTimer>
#include <atomic>
#include <mutex>

#include "apps/desktop/media_service.hpp"
#include "apps/desktop/timeline.hpp"
#include "core/runtime/sound_output.hpp"
#include "engine/audio/mixer.hpp"

namespace librestory {

// Plays the sequence from the playhead. A worker mixes and queues the sound, and
// the samples played by the device move the playhead. Without a device, the
// system clock does.
class Player : public QObject {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(librestory::Timeline* timeline READ timeline WRITE setTimeline NOTIFY timelineChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)

public:
    explicit Player(QObject* parent = nullptr);
    ~Player() override;

    // For tests, while nothing plays. A device that stops counting for longer than
    // the patience is replaced by the system clock.
    static void setOutputs(SoundOutputs, std::chrono::milliseconds patience = std::chrono::seconds{2});

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    Timeline* timeline() const { return timeline_; }
    void setTimeline(Timeline*);
    bool playing() const { return playing_; }
    // What plays without sound and why, or nothing.
    QString message() const { return message_; }
    // Times that the sound queue ran empty since play(), for tests and diagnostics.
    int interruptions() const { return state_->interruptions; }

    Q_INVOKABLE void toggle();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();

Q_SIGNALS:
    void editorChanged();
    void timelineChanged();
    void playingChanged();
    void messageChanged();

private:
    struct State { // written by the worker
        std::atomic<std::int64_t> sample{0}; // of the sequence, that is heard now
        std::atomic<int> interruptions{0};
        std::atomic<bool> finished{false};
        std::atomic<bool> silent{false}; // no device
        std::mutex mutex;
        std::set<std::filesystem::path> failed;
    };

    void start();
    void halt();
    void tick();
    void restart();
    void say(const QString&);
    void work(std::stop_token, std::int64_t first, std::int64_t last);

    Editor* editor_ = nullptr;
    Timeline* timeline_ = nullptr;
    bool playing_ = false;
    QString message_;
    std::shared_ptr<const Sequence> sequence_; // that is playing
    std::uint64_t project_ = 0;
    std::int64_t end_ = 0;   // frame after the last clip
    std::int64_t frame_ = 0; // where this object left the playhead
    QTimer clock_;
    QTimer resume_;
    std::unique_ptr<State> state_ = std::make_unique<State>();
    MediaProcess media_;
    Mixer mixer_; // both are used by the worker while it runs
    std::jthread worker_; // last, so that it stops first
};

} // namespace librestory
