// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/speech.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <chrono>

#include "apps/desktop/media_service.hpp"
#include "workers/speech/client.hpp"

namespace librestory {
namespace {

QString shown(const std::filesystem::path& file) { return QString::fromStdWString(file.filename().wstring()); }

} // namespace

std::filesystem::path& speechProgram() {
    static std::filesystem::path program = programFolder() / "librestory-speech.exe";
    return program;
}

Services& speechServices() {
    static Services start = [] { return startService(speechProgram()); };
    return start;
}

Speech::Model& Speech::wanted() {
    static Model model{QStringLiteral("ggml-parakeet-tdt-0.6b-v3-q8_0.bin"), "4d64e9e96c2792186d072fde0034df0ad670cf680a2f53069052ead827fd600e",
                       QUrl(QStringLiteral("https://huggingface.co/ggml-org/parakeet-GGUF/tree/main")),
                       std::filesystem::path(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdWString()) / "speech"};
    return model;
}

bool Speech::able() {
    std::error_code missing;
    return canHearSpeech() && std::filesystem::exists(speechProgram(), missing);
}

std::filesystem::path Speech::modelFile() {
    for (const auto& folder : {programFolder() / "speech", wanted().folder}) {
        const auto file = folder / wanted().name.toStdWString();
        std::error_code missing;
        if (std::filesystem::is_regular_file(file, missing)) return file;
    }
    return {};
}

void Speech::setEditor(Editor* editor) {
    if (editor == editor_) return;
    cancel();
    editor_ = editor;
    Q_EMIT editorChanged();
}

void Speech::begin() {
    ++number_;
    running_ = true;
    if (!work_) work_.emplace();
    share_ = 0;
    message_.clear();
    Q_EMIT changed();
}

bool Speech::stopped(const QString& message) {
    running_ = false;
    work_.reset();
    message_ = message;
    Q_EMIT changed();
    return false;
}

void Speech::cancel() {
    if (!running_) return;
    worker_.request_stop();
    ++number_;
    stopped({});
}

void Speech::later(std::uint64_t number, std::function<void()> what) {
    // Runs on the interface thread, or never if this object is gone.
    QMetaObject::invokeMethod(this, [this, number, what = std::move(what)] {
        if (number == number_ && running_) what();
    }, Qt::QueuedConnection);
}

void Speech::tell(std::uint64_t number, double share) {
    later(number, [this, share] {
        share_ = share;
        Q_EMIT changed();
    });
}

bool Speech::useModel(const QUrl& url) {
    if (running_) return false;
    const std::filesystem::path file = url.toLocalFile().toStdWString();
    if (!url.isLocalFile() || !Editor::isLocal(file) || !file.is_absolute()) return stopped(tr("Choose a file on this computer"));
    begin();
    worker_ = std::jthread([this, file, number = number_](std::stop_token stop) {
        const auto problem = copy(file, number, stop);
        later(number, [this, problem] { stopped(problem.value_or(QString())); });
    });
    return true;
}

std::optional<QString> Speech::copy(const std::filesystem::path& from, std::uint64_t number, std::stop_token stop) {
    const auto& [name, sha256, page, folder] = wanted();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::filesystem::path file = folder / name.toStdWString();
    std::filesystem::path partial = file;
    partial += ".librestory-partial";
    QFile in(from), out(partial);
    if (!in.open(QIODevice::ReadOnly)) return tr("%1 could not be read").arg(shown(from));
    const auto unwritten = [&] {
        out.close();
        out.remove();
        return tr("The model could not be stored. The disk may be full");
    };
    if (!out.open(QIODevice::WriteOnly)) return unwritten();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const double size = static_cast<double>(std::max<qint64>(1, in.size()));
    for (QByteArray part; !(part = in.read(8 << 20)).isEmpty();) {
        if (stop.stop_requested()) {
            unwritten();
            return std::nullopt;
        }
        hash.addData(part);
        if (out.write(part) != part.size()) return unwritten();
        tell(number, static_cast<double>(in.pos()) / size);
    }
    if (hash.result().toHex() != sha256) {
        unwritten();
        return tr("This is not the right file, or its download is not complete. Its name has to be %1").arg(name);
    }
    if (!out.flush()) return unwritten();
    out.close();
    std::filesystem::rename(partial, file, error);
    if (error) return unwritten();
    return std::nullopt;
}

bool Speech::start(qint64 first, qint64 end) {
    if (running_ || !editor_ || !editor_->isOpen()) return false;
    if (editor_->readOnly()) return stopped(tr("This project is read-only"));
    if (!canHearSpeech()) return stopped(tr("This processor is too old to hear speech"));
    Job job;
    job.model = modelFile();
    if (job.model.empty()) return stopped(tr("The speech model is missing"));
    job.sequence = editor_->sequence();
    const std::int64_t last = lengthOf(*job.sequence);
    job.frames = {std::max<std::int64_t>(0, first), end < 0 ? last : std::min<std::int64_t>(end, last)};
    if (job.frames.empty()) return stopped(tr("There is nothing to hear"));
    for (const auto& [id, asset] : job.sequence->assets) job.paths.emplace(id, editor_->mediaPath(asset));
    begin();
    job.number = number_;
    worker_ = std::jthread([this, job = std::move(job)](std::stop_token stop) {
        std::vector<Cue> cues;
        std::optional<QString> problem;
        try {
            problem = hear(job, cues, stop);
        } catch (const std::bad_alloc&) {
            problem = tr("There is not enough memory");
        }
        later(job.number, [this, problem, cues = std::move(cues), sequence = job.sequence] {
            if (problem) return void(stopped(*problem));
            if (cues.empty()) return void(stopped(tr("No voice was heard")));
            // Their places come from the edit as it was.
            if (editor_->sequence() != sequence) return void(stopped(tr("The edit was changed meanwhile. Start again")));
            const auto count = editor_->addCues(cues);
            if (!count) return void(stopped(editor_->message()));
            stopped(tr("%n subtitle(s) written on a new track", nullptr, *count));
            Q_EMIT finished();
        });
    });
    return true;
}

std::optional<QString> Speech::hear(const Job& job, std::vector<Cue>& cues, std::stop_token stop) {
    // The mixer makes the sound that the model wants. Music would only disturb.
    auto sequence = std::make_shared<Sequence>(*job.sequence);
    sequence->sampleRate = SpeechProcess::rate;
    for (auto& track : sequence->tracks) {
        if (track->kind != TrackKind::Audio) continue;
        auto voices = std::make_shared<Track>(*track);
        std::erase_if(voices->clips, [](const Clip& clip) { return clip.levels.under != 0; });
        for (Clip& clip : voices->clips) clip.levels.space = {}; // words are clearer without it
        track = std::move(voices);
    }
    const auto first = sampleBoundary(job.frames.start, sequence->rate, sequence->sampleRate);
    const auto last = sampleBoundary(job.frames.end, sequence->rate, sequence->sampleRate);
    if (!first || !last) return tr("This edit is too long");
    MediaProcess media(mediaServices());
    Mixer mixer(soundFrom(media));
    mixer.load(sequence, job.paths);

    SpeechProcess speech(speechServices());
    if (const auto error = speech.load(job.model, stop)) {
        if (*error == Error::Cancelled) return std::nullopt;
        return *error == Error::UnsupportedMedia ? tr("The speech model is damaged. Get it again") : tr("The program that hears speech did not start");
    }
    const auto read = [&](std::int64_t at, int count) -> Result<std::vector<float>> {
        const auto stereo = mixer.read(*first + at, count, stop);
        if (!stereo) return stereo.error();
        std::vector<float> both(static_cast<std::size_t>(count));
        for (std::size_t i = 0; i < both.size(); ++i) both[i] = ((*stereo)[i * 2] + (*stereo)[i * 2 + 1]) / 2;
        return both;
    };
    const auto words = speech.hear(*last - *first, read, [&](double share) { tell(job.number, share); }, stop);
    if (stop.stop_requested()) return std::nullopt;
    if (!mixer.failed().empty()) return tr("No sound from %1").arg(shown(*mixer.failed().begin()));
    if (!words) return words.error() == Error::LimitReached ? tr("There is not enough memory") : tr("The program that hears speech stopped");
    cues = phrases(*words, lettersInLine(*sequence));
    for (Cue& cue : cues) {
        cue.start += *first * 1000 / SpeechProcess::rate;
        cue.end += *first * 1000 / SpeechProcess::rate;
        // The process is not trusted to send correct UTF-8.
        cue.text = QString::fromUtf8(cue.text).toStdString();
    }
    return std::nullopt;
}

} // namespace librestory
