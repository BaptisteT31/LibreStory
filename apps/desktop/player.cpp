// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/player.hpp"

#include <QSettings>
#include <QVariantMap>
#include <algorithm>
#include <cmath>

#include "platform/windows/sound_output.hpp"

namespace librestory {
namespace {

SoundOutputs& outputs() {
    static SoundOutputs value = openWindowsSound;
    return value;
}

std::chrono::milliseconds patience{2000};
Player::Devices listed = windowsSounds;

// Keeps time when there is no sound device.
class NoOutput : public SoundOutput {
public:
    explicit NoOutput(int rate) : rate_(rate) {}
    bool write(const std::int16_t*, int count) override {
        if (written_ - played() > rate_ / 5) return false;
        written_ += count;
        return true;
    }
    void start() override { started_ = Clock::now(); }
    std::int64_t played() override {
        if (!started_) return 0;
        const auto time = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - *started_).count();
        return std::min(written_, time * rate_ / 1'000'000);
    }

private:
    using Clock = std::chrono::steady_clock;
    int rate_;
    std::int64_t written_ = 0;
    std::optional<Clock::time_point> started_;
};

} // namespace

void Player::setOutputs(SoundOutputs value, std::chrono::milliseconds limit, Devices devices) {
    if (devices) listed = std::move(devices);
    outputs() = std::move(value);
    patience = limit;
}

Player::Player(QObject* parent)
    : QObject(parent), media_(mediaServices()), mixer_(soundFrom(media_)) {
    const QSettings settings;
    device_ = settings.value(QStringLiteral("sound/device")).toString();
    deviceName_ = settings.value(QStringLiteral("sound/name")).toString();
    // Phase 1: reading the clock each millisecond instead of every four halves
    // the spread between picture and sound.
    clock_.setInterval(1);
    clock_.setTimerType(Qt::PreciseTimer);
    connect(&clock_, &QTimer::timeout, this, &Player::tick);
    // Dragging the playhead would open the device again for every pixel.
    resume_.setInterval(120);
    resume_.setSingleShot(true);
    connect(&resume_, &QTimer::timeout, this, &Player::start);
}

Player::~Player() { halt(); }

void Player::setEditor(Editor* editor) {
    if (editor == editor_) return;
    pause();
    if (editor_) disconnect(editor_, nullptr, this, nullptr);
    editor_ = editor;
    if (editor_)
        connect(editor_, &Editor::changed, this, [this] {
            if (project_ != editor_->project()) {
                pause();
                project_ = editor_->project();
                mixer_.load(nullptr, {});
                media_.close(); // and its files, so that the folder can move
                media_.forgive();
                say({});
            } else if (playing_ && editor_->sequence() != sequence_) {
                restart();
            }
        });
    Q_EMIT editorChanged();
}

void Player::setTimeline(Timeline* timeline) {
    if (timeline == timeline_) return;
    pause();
    if (timeline_) disconnect(timeline_, nullptr, this, nullptr);
    timeline_ = timeline;
    if (timeline_)
        connect(timeline_, &Timeline::viewChanged, this, [this] {
            if (playing_ && timeline_->playhead() != frame_) restart(); // moved by the user
        });
    Q_EMIT timelineChanged();
}

void Player::say(const QString& message) {
    if (message == message_) return;
    message_ = message;
    Q_EMIT messageChanged();
}

QVariantList Player::devices() const {
    const auto entry = [](const QString& id, const QString& name) {
        return QVariantMap{{QStringLiteral("value"), id}, {QStringLiteral("text"), name}};
    };
    QVariantList all{entry({}, tr("Default sound device"))};
    bool connected = device_.isEmpty();
    for (const auto& [id, name] : listed()) {
        all.push_back(entry(QString::fromStdString(id), QString::fromStdString(name)));
        connected = connected || all.back().toMap()[QStringLiteral("value")] == device_;
    }
    if (!connected) all.push_back(entry(device_, tr("%1 (not connected)").arg(deviceName_)));
    return all;
}

void Player::setDevice(const QString& id) {
    if (id == device_) return;
    QString name;
    for (const auto& device : listed())
        if (QString::fromStdString(device.id) == id) name = QString::fromStdString(device.name);
    if (!id.isEmpty() && name.isEmpty()) return; // it has just gone
    device_ = id;
    deviceName_ = name;
    QSettings settings;
    settings.setValue(QStringLiteral("sound/device"), device_);
    settings.setValue(QStringLiteral("sound/name"), deviceName_);
    Q_EMIT deviceChanged();
    if (playing_) restart();
}

void Player::toggle() { playing_ ? pause() : play(); }

void Player::play() {
    if (playing_ || !editor_ || !timeline_ || !editor_->isOpen()) return;
    playing_ = true;
    Q_EMIT playingChanged();
    start();
}

void Player::pause() {
    halt();
    quiet();
    if (!std::exchange(playing_, false)) return;
    sequence_.reset();
    Q_EMIT playingChanged();
}

void Player::halt() {
    clock_.stop();
    resume_.stop();
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void Player::restart() {
    halt();
    frame_ = timeline_->playhead();
    resume_.start();
}

void Player::start() {
    halt();
    sequence_ = editor_->sequence();
    end_ = 0;
    if (sequence_)
        for (const auto& track : sequence_->tracks)
            if (!track->clips.empty()) end_ = std::max(end_, track->clips.back().frames.end);
    if (end_ == 0) return pause();
    frame_ = timeline_->playhead() < end_ ? timeline_->playhead() : 0;
    timeline_->goTo(frame_);
    const auto first = sampleBoundary(frame_, sequence_->rate, sequence_->sampleRate);
    const auto last = sampleBoundary(end_, sequence_->rate, sequence_->sampleRate);
    if (!first || !last) return pause();
    Mixer::Paths paths;
    for (const auto& [id, asset] : sequence_->assets) paths.emplace(id, editor_->mediaPath(asset));
    mixer_.load(sequence_, std::move(paths));
    state_ = std::make_unique<State>();
    state_->sample = *first;
    worker_ = std::jthread([this, first = *first, last = *last, device = device_.toStdString()](std::stop_token stop) { work(stop, first, last, device); });
    clock_.start();
}

void Player::quiet() {
    level_ = {};
    limited_ = false;
    Q_EMIT levelChanged();
}

// Sixty times a second is enough for the eye.
void Player::measure(std::int64_t sample) {
    if (sinceLevel_.isValid() && sinceLevel_.elapsed() < 16) return;
    const qreal seconds = sinceLevel_.isValid() ? static_cast<qreal>(sinceLevel_.restart()) / 1000 : 0;
    if (!sinceLevel_.isValid()) sinceLevel_.start();
    const auto before = level_;
    const bool wasLimited = limited_;
    for (qreal& level : level_) {
        level *= std::pow(10., -seconds); // 20 dB per second
        if (level < 1e-4) level = 0;
    }
    if (limited_ && sinceLimit_.elapsed() > 1000) limited_ = false;
    {
        const std::lock_guard lock(state_->mutex);
        while (!state_->blocks.empty() && state_->blocks.front().first < sample) {
            const Block& block = state_->blocks.front();
            for (std::size_t c = 0; c < 2; ++c) level_[c] = std::max(level_[c], static_cast<qreal>(block.peak[c]));
            if (block.limited) {
                limited_ = true;
                sinceLimit_.start();
            }
            state_->blocks.pop_front();
        }
    }
    if (level_ != before || limited_ != wasLimited) Q_EMIT levelChanged();
}

void Player::tick() {
    {
        const std::lock_guard lock(state_->mutex);
        if (!state_->failed.empty())
            say(tr("No sound from %1").arg(QString::fromStdWString(state_->failed.begin()->filename().wstring())));
        else if (state_->silent) say(tr("No sound device was found, so this plays without sound"));
        else say(state_->instead ? tr("%1 is not available, so this plays on the default sound device").arg(deviceName_) : QString());
    }
    if (state_->finished) {
        // The end is after the last picture, so playing again starts over.
        frame_ = end_;
        pause();
        timeline_->goTo(end_);
        return;
    }
    // The last frame whose first sample was played.
    const std::int64_t sample = state_->sample;
    measure(sample);
    std::int64_t frame = floor(Rational{sample} * sequence_->rate / Rational{sequence_->sampleRate});
    const auto boundary = [&](std::int64_t f) { return *sampleBoundary(f, sequence_->rate, sequence_->sampleRate); };
    if (boundary(frame + 1) <= sample) ++frame;
    else if (boundary(frame) > sample) --frame;
    frame = std::min(frame, end_ - 1);
    if (frame <= frame_) return;
    frame_ = frame;
    timeline_->goTo(frame);
}

void Player::work(std::stop_token stop, std::int64_t first, std::int64_t last, std::string device) {
    const PlaybackPriority priority;
    ShortWait wait;
    const int rate = sequence_->sampleRate;
    mixer_.prepare(first, stop);
    if (stop.stop_requested()) return;
    std::unique_ptr<SoundOutput> output = outputs()(rate, device);
    // The chosen device, then the default one, then silence.
    const auto next = [&] {
        output.reset();
        if (!std::exchange(device, {}).empty() && (output = outputs()(rate, {}))) {
            state_->instead = true;
            return;
        }
        output = std::make_unique<NoOutput>(rate);
        state_->silent = true;
    };
    if (!output) next();
    std::vector<std::int16_t> block;
    // Some drivers stop counting shortly before the end, so silence follows it.
    const std::int64_t queued = last + rate / 10;
    std::int64_t written = first;
    bool started = false, empty = false;
    auto moved = std::chrono::steady_clock::now();
    while (!stop.stop_requested()) {
        while (written < queued && !stop.stop_requested()) {
            if (block.empty()) {
                const int count = static_cast<int>(std::min<std::int64_t>(SoundOutput::blockSize, queued - written));
                const auto mixed = mixer_.read(written, count, stop);
                if (stop.stop_requested()) return;
                block.resize(static_cast<std::size_t>(count) * 2);
                if (mixed)
                    std::transform(mixed->begin(), mixed->end(), block.begin(), [](float value) {
                        return static_cast<std::int16_t>(std::lrint(std::clamp(value * 32768.f, -32768.f, 32767.f)));
                    });
                Block heard{written, {}, mixed && mixer_.reduction() < 1};
                if (mixed)
                    for (std::size_t i = 0; i < mixed->size(); ++i) heard.peak[i % 2] = std::max(heard.peak[i % 2], std::abs((*mixed)[i]));
                const std::lock_guard lock(state_->mutex);
                state_->failed = mixer_.failed();
                state_->blocks.push_back(heard);
            }
            if (!output->write(block.data(), static_cast<int>(block.size() / 2))) break;
            written += static_cast<std::int64_t>(block.size() / 2);
            block.clear();
        }
        const auto now = std::chrono::steady_clock::now();
        if (!std::exchange(started, true)) {
            output->start();
            moved = now;
        }
        const std::int64_t sample = first + output->played();
        if (sample != state_->sample) moved = now;
        state_->sample = sample;
        if (sample >= last) {
            state_->finished = true;
            return;
        }
        const bool dry = sample >= written;
        if (dry && !empty) ++state_->interruptions;
        empty = dry;
        if (now - moved > patience) {
            next(); // the device is gone, so continue from here
            first = written = sample;
            block.clear();
            started = false;
            continue;
        }
        wait();
    }
}

} // namespace librestory
