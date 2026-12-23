// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/exporter.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <new>

#include "apps/desktop/renderer.hpp"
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

std::int64_t endOf(const Sequence& sequence) {
    std::int64_t end = 0;
    for (const auto& track : sequence.tracks)
        if (!track->clips.empty()) end = std::max(end, track->clips.back().frames.end);
    return end;
}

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

} // namespace

int Exporter::canvasSide() const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    return sequence ? std::min(sequence->width, sequence->height) : 0;
}

double Exporter::estimate(int side, double quality, qint64 first, qint64 end) const {
    const auto sequence = editor_ ? editor_->sequence() : nullptr;
    if (!sequence) return 0;
    const std::int64_t last = endOf(*sequence), frames = (end < 0 ? last : std::min<std::int64_t>(end, last)) - std::max<qint64>(0, first);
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
    Q_EMIT changed();
    return false;
}

bool Exporter::start(const QUrl& url, int side, double quality, qint64 first, qint64 end) {
    if (running_ || !editor_ || !editor_->isOpen()) return false;
    succeeded_ = false;
    Job job;
    job.sequence = editor_->sequence();
    job.file = url.toLocalFile().toStdWString();
    if (!url.isLocalFile() || !Editor::isLocal(job.file) || !job.file.is_absolute())
        return refuse(tr("An export can only be written on this computer, not to a network path"));
    const QString extension = QString::fromStdWString(job.file.extension().wstring()).toLower();
    job.lossless = extension == QStringLiteral(".mkv");
    if (!job.lossless && extension != QStringLiteral(".mp4")) return refuse(tr("The name of an export has to end in .mp4 or .mkv"));
    const std::int64_t last = endOf(*job.sequence);
    job.frames = {std::max<std::int64_t>(0, first), end < 0 ? last : std::min<std::int64_t>(end, last)};
    if (!(quality > 0 && quality <= 4)) return false;
    job.size = sized(*job.sequence, side);
    job.bitRate = bitRate(*job.sequence, job.size, quality);
    if (last > 0 && job.frames.empty()) return refuse(tr("There is nothing between the marks"));
    if (last == 0) return refuse(tr("There is nothing to export yet"));
    job.partial = job.file;
    job.partial += L".librestory-partial";
    for (const auto& [id, asset] : job.sequence->assets) {
        const auto path = editor_->mediaPath(asset);
        if (!path.empty() && (same(path, job.file) || same(path, job.partial)))
            return refuse(tr("%1 is used by this project. Choose another name").arg(shown(job.file)));
        job.paths.emplace(id, path);
    }
    job.files = editor_->files();
    job.number = ++number_;
    running_ = true;
    message_ = tr("Exporting %1: %2 %").arg(shown(job.file)).arg(0);
    Q_EMIT changed();
    worker_ = std::jthread([this, job = std::move(job)](std::stop_token stop) { work(job, stop); });
    return true;
}

void Exporter::cancel() {
    if (!running_) return;
    worker_.request_stop();
    ++number_;
    running_ = false;
    message_ = tr("Export stopped");
    Q_EMIT changed();
}

void Exporter::report(const Job& job, bool finished, bool success, const QString& text) {
    // Runs on the interface thread, or never if this object is gone.
    QMetaObject::invokeMethod(this, [this, number = job.number, finished, success, text] {
        if (number != number_) return;
        running_ = !finished;
        succeeded_ = success;
        message_ = text;
        Q_EMIT changed();
    }, Qt::QueuedConnection);
}

void Exporter::work(const Job& job, std::stop_token stop) {
    bool encoderFailed = false;
    const auto attempt = [&](bool hardware) -> std::optional<QString> {
        try {
            return write(job, hardware, encoderFailed, stop);
        } catch (const std::bad_alloc&) {
            return tr("there is not enough memory");
        }
    };
    auto problem = attempt(true);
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
    report(job, true, !problem, problem ? tr("Export failed: %1").arg(*problem) : tr("Exported to %1").arg(shown(job.file)));
}

std::optional<QString> Exporter::write(const Job& job, bool hardware, bool& encoderFailed, std::stop_token stop) {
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
    const auto pathOf = [&](const Asset& asset) {
        const auto found = std::ranges::find_if(sequence.assets, [&](const auto& entry) { return &entry.second == &asset; });
        return found == sequence.assets.end() ? std::filesystem::path{} : job.paths.at(found->first);
    };
    // Pictures are made on another thread while earlier ones are encoded.
    struct Made { Renderer::Shared image; QString problem; };
    const auto make = [&](std::int64_t frame, std::stop_token ended) -> Made {
        const auto plan = Plan::compile(sequence, {frame, frame + 1});
        if (!plan) return {nullptr, tr("this edit cannot be written to a file")};
        const auto targets = Renderer::targets(sequence, **plan, frame, size, pathOf);
        const auto layers = renderer.visible(targets, size, ended);
        if (!layers.problem.isEmpty()) return {nullptr, layers.problem};
        return {Renderer::draw(layers, size), {}};
    };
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
    int percent = 0;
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
        if (const auto error = writer.sound(*sound)) return explain(*error);
        const int now = static_cast<int>((frame + 1 - job.frames.start) * 100 / (job.frames.end - job.frames.start));
        if (now != percent) {
            percent = now;
            report(job, false, false, tr("Exporting %1: %2 %").arg(shown(job.file)).arg(percent));
        }
    }
    if (const auto error = writer.finish()) return explain(*error);
    return std::nullopt;
}

} // namespace librestory
