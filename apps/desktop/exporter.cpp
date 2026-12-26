// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/exporter.hpp"

#include <QFile>
#include <QImage>
#include <QLocale>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <fstream>
#include <mutex>
#include <new>

#include "apps/desktop/renderer.hpp"
#include "engine/audio/loudness.hpp"
#include "engine/media/writer.hpp"

namespace librestory {
namespace {

QString shown(const std::filesystem::path& file) { return QString::fromStdWString(file.filename().wstring()); }

bool same(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code missing;
    return std::filesystem::equivalent(a, b, missing) && !missing;
}

// Makes values on one thread for another one, in order and a few ahead. The thread
// lasts, because a new one for each picture started 10 ms late and more while the
// encoder was working.
template <class T>
class Ahead {
public:
    static constexpr std::size_t most = 2; // large pictures

    template <class Make>
    Ahead(std::int64_t first, std::int64_t end, Make make)
        : thread_([this, first, end, make = std::move(make)](std::stop_token stop) {
              try {
                  for (std::int64_t i = first; i < end; ++i) {
                      T value = make(i, stop);
                      std::unique_lock lock(mutex_);
                      if (!changed_.wait(lock, stop, [&] { return ready_.size() < most; })) return;
                      ready_.push_back(std::move(value));
                      changed_.notify_all();
                  }
              } catch (...) {
                  const std::lock_guard lock(mutex_);
                  failure_ = std::current_exception();
                  changed_.notify_all();
              }
          }) {}

    // The next value. Throws what making it threw.
    T take() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return !ready_.empty() || failure_; });
        if (ready_.empty()) std::rethrow_exception(failure_);
        T value = std::move(ready_.front());
        ready_.pop_front();
        changed_.notify_all();
        return value;
    }

    // Ends early. The value being made and an error in its place can still be taken.
    void stop() { thread_.request_stop(); }

private:
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<T> ready_;
    std::exception_ptr failure_;
    std::jthread thread_; // last, so that it stops first
};

// The canvas, or the same shape with this shorter side. Never larger, and even.
QSize sized(const Sequence& sequence, int side) {
    const int shorter = std::min(sequence.width, sequence.height);
    if (side <= 0 || side >= shorter) return {sequence.width, sequence.height};
    const auto scaled = [&](int pixels) { return std::max(2, static_cast<int>(std::lround(static_cast<double>(pixels) * side / shorter / 2)) * 2); };
    return {scaled(sequence.width), scaled(sequence.height)};
}

std::int64_t bitRate(const Sequence& sequence, QSize size, double quality) {
    return std::max<std::int64_t>(200'000, std::llround(static_cast<double>(goodBitRate(size.width(), size.height(), sequence.rate)) * quality));
}

// Tells how far an export is, whenever the text changes.
class Progress {
public:
    std::optional<QString> at(std::int64_t done, std::int64_t all) {
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start_;
        QString text = Exporter::progress(static_cast<double>(done) / static_cast<double>(all), elapsed.count());
        if (text == last_) return std::nullopt;
        return last_ = std::move(text);
    }

private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    QString last_;
};

} // namespace

QString Exporter::progress(double share, double elapsed) {
    const QString done = tr("%1 %").arg(static_cast<int>(share * 100));
    // The first seconds say little, because encoders and files are still being opened.
    if (elapsed < 3 || share < .01 || share >= 1) return done;
    const double left = elapsed * (1 - share) / share;
    if (left < 55) return tr("%1, about %2 s left").arg(done).arg(static_cast<int>(std::ceil(left / 5)) * 5);
    const int minutes = static_cast<int>(std::ceil(left / 60 - .1));
    if (minutes < 60) return tr("%1, about %2 min left").arg(done).arg(minutes);
    return tr("%1, about %2 h %3 min left").arg(done).arg(minutes / 60).arg(minutes % 60);
}

int Exporter::canvasSide() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    return sequence ? std::min(sequence->width, sequence->height) : 0;
}

double Exporter::estimate(int side, double quality, qint64 first, qint64 end) const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return 0;
    const std::int64_t last = lengthOf(*sequence), frames = (end < 0 ? last : std::min<std::int64_t>(end, last)) - std::max<qint64>(0, first);
    if (frames <= 0) return 0;
    const double seconds = static_cast<double>(frames) * static_cast<double>(sequence->rate.den()) / static_cast<double>(sequence->rate.num());
    return (static_cast<double>(bitRate(*sequence, sized(*sequence, side), quality)) + MediaWriter::soundBitRate) * seconds / 8;
}

void Exporter::setEditor(Editor* editor) {
    if (editor == editor_) return;
    if (editor_) disconnect(editor_, nullptr, this, nullptr);
    editor_ = editor;
    if (editor_)
        connect(editor_, &Editor::changed, this, [this] {
            if (running_ || message_.isEmpty()) return;
            message_.clear();
            Q_EMIT changed();
        });
    Q_EMIT editorChanged();
}

bool Exporter::refuse(const QString& why) {
    message_ = why;
    if (running_) refusal_.setRemainingTime(5000);
    Q_EMIT changed();
    return false;
}

bool Exporter::start(const QUrl& url, int side, double quality, qint64 first, qint64 end, double loudness) {
    if (!editor_ || !editor_->isOpen()) return false;
    Job job;
    job.sequence = editor_->sequence();
    job.file = url.toLocalFile().toStdWString();
    if (!url.isLocalFile() || !Editor::isLocal(job.file) || !job.file.is_absolute())
        return refuse(tr("An export can only be written on this computer, not to a network path"));
    const QString extension = QString::fromStdWString(job.file.extension().wstring()).toLower();
    job.lossless = extension == QStringLiteral(".mkv");
    job.sound = extension == QStringLiteral(".wav");
    job.picture = extension == QStringLiteral(".png");
    if (!job.lossless && !job.sound && !job.picture && extension != QStringLiteral(".mp4")) return refuse(tr("The name of an export has to end in .mp4, .mkv, .wav or .png"));
    const std::int64_t last = lengthOf(*job.sequence);
    job.frames = {std::max<std::int64_t>(0, first), end < 0 ? last : std::min<std::int64_t>(end, last)};
    if (!(quality > 0 && quality <= 4) || !(loudness == 0 || (loudness >= -40 && loudness <= -5))) return false;
    if (job.picture) job.frames.end = std::min(job.frames.end, job.frames.start + 1);
    else job.loudness = loudness;
    job.size = sized(*job.sequence, side);
    job.bitRate = bitRate(*job.sequence, job.size, quality);
    if (last > 0 && job.picture && job.frames.empty()) return refuse(tr("There is no picture at this place"));
    if (last > 0 && job.frames.empty()) return refuse(tr("There is nothing between the marks"));
    if (last == 0) return refuse(tr("There is nothing to export yet"));
    job.partial = job.file;
    job.partial += L".librestory-partial";
    job.looks = editor_->looks();
    for (const auto& [id, asset] : job.sequence->assets) {
        const auto path = editor_->mediaPath(asset);
        if (!path.empty() && (same(path, job.file) || same(path, job.partial)))
            return refuse(tr("%1 is used by this project. Choose another name").arg(shown(job.file)));
        job.paths.emplace(id, path);
    }
    // Names in other letters are one file, which may not exist yet.
    const auto lower = [](const std::filesystem::path& file) { return QString::fromStdWString(file.lexically_normal().wstring()).toCaseFolded(); };
    if (running_ && (lower(current_) == lower(job.file) || std::ranges::any_of(waiting_, [&](const Job& other) { return lower(other.file) == lower(job.file); })))
        return refuse(tr("%1 is already being exported. Choose another name").arg(shown(job.file)));
    job.files = editor_->files();
    if (running_) {
        waiting_.push_back(std::move(job));
        Q_EMIT changed();
        return true;
    }
    done_ = 0;
    problems_.clear();
    launch(std::move(job));
    return true;
}

void Exporter::launch(Job job) {
    job.number = ++number_;
    current_ = job.file;
    running_ = true;
    if (!work_) work_.emplace();
    message_ = tr("Exporting %1: %2 %").arg(shown(job.file)).arg(0);
    Q_EMIT changed();
    worker_ = std::jthread([this, job = std::move(job)](std::stop_token stop) mutable { work(std::move(job), stop); });
}

void Exporter::cancel() {
    if (!running_) return;
    worker_.request_stop();
    ++number_;
    running_ = false;
    work_.reset();
    done_ = 0;
    message_ = waiting_.empty() ? tr("Export stopped") : tr("Export stopped, and %n waiting", nullptr, waiting());
    waiting_.clear();
    refusal_ = {};
    Q_EMIT changed();
}

void Exporter::report(const Job& job, bool finished, bool success, const QString& text) {
    // Runs on the interface thread, or never if this object is gone.
    QMetaObject::invokeMethod(this, [this, number = job.number, finished, success, text] {
        if (number != number_) return;
        if (finished) {
            ++done_;
            if (!success) problems_.push_back(text);
            if (!waiting_.empty()) {
                Job next = std::move(waiting_.front());
                waiting_.pop_front();
                return launch(std::move(next));
            }
            running_ = false;
            work_.reset();
            refusal_ = {};
            message_ = done_ == 1 ? text : tr("%1 of %2 exports are finished").arg(done_ - problems_.size()).arg(done_);
            if (done_ > 1) for (const QString& problem : problems_) message_ += QStringLiteral(". ") + problem;
        } else if (refusal_.hasExpired()) {
            message_ = waiting_.empty() ? text : tr("%1. %n more waiting", nullptr, waiting()).arg(text);
        }
        Q_EMIT changed();
    }, Qt::QueuedConnection);
}

std::optional<QString> Exporter::measure(Job& job, std::stop_token stop) {
    const Sequence& sequence = *job.sequence;
    MediaProcess media(mediaServices());
    Mixer mixer(soundFrom(media));
    mixer.load(job.sequence, job.paths);
    const auto first = sampleBoundary(job.frames.start, sequence.rate, sequence.sampleRate);
    const auto last = sampleBoundary(job.frames.end, sequence.rate, sequence.sampleRate);
    if (!first || !last) return tr("this edit cannot be written to a file");
    // So low that nothing is limited, and exactly undone.
    constexpr float low = 1.f / 1024;
    mixer.setGain(static_cast<double>(low));
    Progress progress;
    LoudnessMeter meter(sequence.sampleRate);
    for (std::int64_t at = *first; at < *last;) {
        const auto count = std::min<std::int64_t>(*last - at, sequence.sampleRate);
        const auto sound = mixer.read(at, static_cast<int>(count), stop);
        if (stop.stop_requested()) return std::nullopt;
        if (!mixer.failed().empty()) return tr("no sound from %1").arg(shown(*mixer.failed().begin()));
        if (!sound) return tr("this edit cannot be written to a file");
        std::vector<float> whole = *sound;
        for (float& value : whole) value /= low;
        meter.add(whole);
        at += count;
        if (const auto now = progress.at(at - *first, *last - *first)) report(job, false, false, tr("Measuring the sound of %1: %2").arg(shown(job.file), *now));
    }
    // More than 40 dB would only raise the noise of a recording without a voice.
    if (const auto now = meter.value()) job.gain = std::pow(10, std::min(40., job.loudness - *now) / 20);
    return std::nullopt;
}

void Exporter::work(Job job, std::stop_token stop) {
    bool encoderFailed = false;
    std::optional<double> loudness;
    const auto attempt = [&](bool hardware) -> std::optional<QString> {
        try {
            if (job.picture) return writePicture(job, stop);
            return job.sound ? writeSound(job, loudness, stop) : write(job, hardware, encoderFailed, loudness, stop);
        } catch (const std::bad_alloc&) {
            return tr("there is not enough memory");
        }
    };
    std::optional<QString> problem;
    if (job.loudness != 0) {
        try {
            problem = measure(job, stop);
        } catch (const std::bad_alloc&) {
            problem = tr("there is not enough memory");
        }
    }
    if (!problem && !stop.stop_requested()) problem = attempt(true);
    // A GPU can refuse to go on, for example when its driver restarts.
    if (problem && encoderFailed && !stop.stop_requested()) problem = attempt(false);
    if (!problem && !stop.stop_requested()) {
        // On the disk first, then under its name.
        std::error_code error;
        const auto size = std::filesystem::file_size(job.partial, error);
        if (error || !job.files->writeAt(job.partial, size, {}) || !job.files->replace(job.partial, job.file))
            problem = tr("%1 could not be written. It may be open in another program, or the disk may be full").arg(shown(job.file));
    }
    if (problem || stop.stop_requested()) job.files->remove(job.partial);
    QString result = problem ? tr("Export failed: %1").arg(*problem) : tr("Exported to %1").arg(shown(job.file));
    if (!problem && loudness) {
        result += tr(". Loudness: %1 LUFS").arg(QLocale().toString(*loudness, 'f', 1));
        if (job.loudness != 0 && std::abs(*loudness - job.loudness) > .5) result += tr(", because the sound is too uneven or too quiet for %1").arg(job.loudness);
    }
    report(job, true, !problem, result);
}

Exporter::Made Exporter::compose(Renderer& renderer, const Job& job, std::int64_t frame, std::stop_token stop) {
    const Sequence& sequence = *job.sequence;
    const auto pathOf = [&](const Asset& asset) {
        const auto found = std::ranges::find_if(sequence.assets, [&](const auto& entry) { return &entry.second == &asset; });
        return found == sequence.assets.end() ? std::filesystem::path{} : job.paths.at(found->first);
    };
    const auto plan = Plan::compile(sequence, {frame, frame + 1});
    if (!plan) return {nullptr, tr("this edit cannot be written to a file")};
    const auto targets = Renderer::targets(sequence, **plan, frame, job.size, pathOf, job.looks);
    const auto layers = renderer.visible(targets, job.size, stop);
    if (!layers.problem.isEmpty()) return {nullptr, layers.problem};
    return {Renderer::draw(layers, job.size), {}};
}

std::optional<QString> Exporter::writePicture(const Job& job, std::stop_token stop) {
    Renderer renderer;
    const auto [image, problem] = compose(renderer, job, job.frames.start, stop);
    if (stop.stop_requested()) return std::nullopt;
    if (!problem.isEmpty()) return problem;
    if (!image) return tr("there is no picture at this place");
    const QImage shot(reinterpret_cast<const uchar*>(image->pixels.data()), image->width, image->height, image->width * 4, QImage::Format_RGB32);
    QFile out(QString::fromStdWString(job.partial.wstring()));
    if (!out.open(QIODevice::WriteOnly) || !shot.save(&out, "PNG") || !out.flush()) return tr("%1 could not be written. The disk may be full").arg(shown(job.file));
    return std::nullopt;
}

std::optional<QString> Exporter::write(const Job& job, bool hardware, bool& encoderFailed, std::optional<double>& loudness, std::stop_token stop) {
    encoderFailed = false;
    const Sequence& sequence = *job.sequence;
    const QSize size = job.size;
    const auto explain = [&](Error error) {
        encoderFailed = error == Error::EncodeFailed;
        switch (error) {
        case Error::EncodeFailed: return tr("the video encoder of this computer stopped");
        case Error::UnsupportedMedia: return tr("this computer has no encoder for %1 x %2 pixels at this frame rate").arg(size.width()).arg(size.height());
        case Error::WriteFailed: return tr("%1 could not be written. The disk may be full").arg(shown(job.file));
        default: return tr("this edit cannot be written to a file");
        }
    };
    Renderer renderer;
    MediaProcess media(mediaServices());
    Mixer mixer(soundFrom(media));
    mixer.load(job.sequence, job.paths);
    mixer.setGain(job.gain);
    // Pictures are made on another thread while earlier ones are encoded.
    const auto make = [&](std::int64_t frame, std::stop_token ended) { return compose(renderer, job, frame, ended); };
    const auto black = [&] {
        const auto count = static_cast<std::size_t>(size.width()) * static_cast<std::size_t>(size.height());
        return std::make_shared<const Image>(Image{size.width(), size.height(), Pixels(count, 0xff000000u)});
    }();
    Ahead<Made> pictures(job.frames.start, job.frames.end, make);
    const std::stop_callback forward(stop, [&] { pictures.stop(); });
    // After the pictures have begun, because the encoder of a GPU opens slowly.
    auto created = MediaWriter::create(job.partial, {size.width(), size.height(), sequence.rate, sequence.sampleRate, job.lossless, hardware, job.bitRate});
    if (!created) return explain(created.error());
    MediaWriter writer = std::move(created).value();
    Progress progress;
    LoudnessMeter meter(sequence.sampleRate);
    for (std::int64_t frame = job.frames.start; frame < job.frames.end; ++frame) {
        Made made = pictures.take();
        if (stop.stop_requested()) return std::nullopt;
        if (!made.problem.isEmpty()) return tr("frame %1, %2").arg(frame).arg(made.problem);
        if (!made.image) made.image = black;
        if (const auto error = writer.picture(*made.image)) return explain(*error);
        const auto first = sampleBoundary(frame, sequence.rate, sequence.sampleRate);
        const auto last = sampleBoundary(frame + 1, sequence.rate, sequence.sampleRate);
        if (!first || !last) return explain(Error::Overflow);
        const auto sound = mixer.read(*first, static_cast<int>(*last - *first), stop);
        if (stop.stop_requested()) return std::nullopt;
        if (!mixer.failed().empty()) return tr("no sound from %1").arg(shown(*mixer.failed().begin()));
        if (!sound) return explain(sound.error());
        meter.add(*sound);
        if (const auto error = writer.sound(*sound)) return explain(*error);
        if (const auto now = progress.at(frame + 1 - job.frames.start, job.frames.end - job.frames.start))
            report(job, false, false, tr("Exporting %1: %2").arg(shown(job.file), *now));
    }
    if (const auto error = writer.finish()) return explain(*error);
    loudness = meter.value();
    return std::nullopt;
}

std::optional<QString> Exporter::writeSound(const Job& job, std::optional<double>& loudness, std::stop_token stop) {
    const Sequence& sequence = *job.sequence;
    const auto unwritable = [&] { return tr("%1 could not be written. The disk may be full").arg(shown(job.file)); };
    MediaProcess media(mediaServices());
    Mixer mixer(soundFrom(media));
    mixer.load(job.sequence, job.paths);
    mixer.setGain(job.gain);
    const auto first = sampleBoundary(job.frames.start, sequence.rate, sequence.sampleRate);
    const auto last = sampleBoundary(job.frames.end, sequence.rate, sequence.sampleRate);
    constexpr std::int64_t each = 6; // bytes of a stereo sample
    if (!first || !last || (*last - *first) * each > 0xffffffff - 36) return tr("this is too long for a .wav file, which ends at 4 GB");

    std::string bytes;
    const auto put = [&](std::int64_t value, int size) {
        for (int i = 0; i < size; ++i) bytes.push_back(static_cast<char>(static_cast<std::uint64_t>(value) >> (8 * i) & 0xff));
    };
    const std::int64_t size = (*last - *first) * each;
    bytes = "RIFF";
    put(36 + size, 4);
    bytes += "WAVEfmt ";
    put(16, 4);
    put(1, 2); // whole numbers
    put(2, 2);
    put(sequence.sampleRate, 4);
    put(sequence.sampleRate * each, 4);
    put(each, 2);
    put(24, 2);
    bytes += "data";
    put(size, 4);
    std::ofstream out(job.partial, std::ios::binary | std::ios::trunc);
    Progress progress;
    LoudnessMeter meter(sequence.sampleRate);
    for (std::int64_t at = *first; at < *last;) {
        const auto count = std::min<std::int64_t>(*last - at, sequence.sampleRate);
        const auto sound = mixer.read(at, static_cast<int>(count), stop);
        if (stop.stop_requested()) return std::nullopt;
        if (!mixer.failed().empty()) return tr("no sound from %1").arg(shown(*mixer.failed().begin()));
        if (!sound) return tr("this edit cannot be written to a file");
        meter.add(*sound);
        for (const float value : *sound) put(std::llround(std::clamp(static_cast<double>(value), -1., 1.) * 8388607), 3);
        if (!out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return unwritable();
        bytes.clear();
        at += count;
        if (const auto now = progress.at(at - *first, *last - *first)) report(job, false, false, tr("Exporting %1: %2").arg(shown(job.file), *now));
    }
    out.close();
    if (!out) return unwritable();
    loudness = meter.value();
    return std::nullopt;
}

} // namespace librestory
