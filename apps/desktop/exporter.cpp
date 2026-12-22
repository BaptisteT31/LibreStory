// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/exporter.hpp"

#include <algorithm>
#include <future>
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

} // namespace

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

bool Exporter::start(const QUrl& url) {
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
    for (const auto& track : job.sequence->tracks)
        if (!track->clips.empty()) job.end = std::max(job.end, track->clips.back().frames.end);
    if (job.end == 0) return refuse(tr("There is nothing to export yet"));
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
    const QSize size(sequence.width, sequence.height);
    const auto explain = [&](Error error) {
        encoderFailed = error == Error::EncodeFailed;
        switch (error) {
        case Error::EncodeFailed: return tr("the video encoder of this computer stopped");
        case Error::UnsupportedMedia: return tr("this computer has no encoder for %1 x %2 pixels at this frame rate").arg(size.width()).arg(size.height());
        case Error::WriteFailed: return tr("%1 could not be written. The disk may be full").arg(shown(job.file));
        default: return tr("this edit cannot be written to a file");
        }
    };
    auto created = MediaWriter::create(job.partial, {size.width(), size.height(), sequence.rate, sequence.sampleRate, job.lossless, hardware});
    if (!created) return explain(created.error());
    MediaWriter writer = std::move(created).value();

    Renderer renderer;
    MediaProcess media(mediaServices());
    Mixer mixer(soundFrom(media));
    mixer.load(job.sequence, job.paths);
    const auto pathOf = [&](const Asset& asset) {
        const auto found = std::ranges::find_if(sequence.assets, [&](const auto& entry) { return &entry.second == &asset; });
        return found == sequence.assets.end() ? std::filesystem::path{} : job.paths.at(found->first);
    };
    // Pictures are made on another thread while the previous one is encoded.
    struct Made { Renderer::Shared image; QString problem; };
    const auto make = [&](std::int64_t frame) -> Made {
        const auto plan = Plan::compile(sequence, {frame, frame + 1});
        if (!plan) return {nullptr, tr("this edit cannot be written to a file")};
        const auto targets = Renderer::targets(sequence, **plan, frame, size, pathOf);
        const auto layers = renderer.visible(targets, size, stop);
        if (!layers.problem.isEmpty()) return {nullptr, layers.problem};
        return {Renderer::draw(layers, size), {}};
    };
    const auto black = [&] {
        const auto count = static_cast<std::size_t>(size.width()) * static_cast<std::size_t>(size.height());
        return std::make_shared<const Image>(Image{size.width(), size.height(), std::vector<std::uint32_t>(count, 0xff000000u)});
    }();
    auto next = std::async(std::launch::async, make, 0);
    int percent = 0;
    for (std::int64_t frame = 0; frame < job.end; ++frame) {
        Made made = next.get();
        if (stop.stop_requested()) return std::nullopt;
        if (!made.problem.isEmpty()) return tr("frame %1, %2").arg(frame).arg(made.problem);
        if (frame + 1 < job.end) next = std::async(std::launch::async, make, frame + 1);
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
        const int now = static_cast<int>((frame + 1) * 100 / job.end);
        if (now != percent) {
            percent = now;
            report(job, false, false, tr("Exporting %1: %2 %").arg(shown(job.file)).arg(percent));
        }
    }
    if (const auto error = writer.finish()) return explain(*error);
    return std::nullopt;
}

} // namespace librestory
