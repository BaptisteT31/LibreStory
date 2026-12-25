// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/waveforms.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include "apps/desktop/media_service.hpp"
#include "engine/audio/loudness.hpp"

namespace librestory {

namespace {

// A stored shape: this, the values, the pairs of the tenths and the SHA-256 of all that.
struct Header {
    char kind[8] = {'L', 'S', 'S', 'O', 'U', 'N', 'D', '1'}; // the last one changes with the measurement
    std::int64_t first = 0, firstTenth = 0;
    std::uint64_t values = 0, tenths = 0;
};
constexpr qint64 mark = 32, largest = 100'000'000;
constexpr auto ending = ".sound";

// In milliseconds. The standard library of MinGW has whole seconds only.
qint64 changed(const std::filesystem::path& file) { return QFileInfo(file).lastModified().toMSecsSinceEpoch(); }

// Where the shape of a file belongs, or nothing. Another size or time is another file.
std::filesystem::path placeOf(const std::filesystem::path& folder, const Waveforms::Key& key) {
    std::error_code error;
    const auto size = std::filesystem::file_size(key.file, error);
    if (folder.empty() || error) return {};
    const qint64 time = changed(key.file);
    const QString name = QString::fromStdWString(key.file.lexically_normal().generic_wstring());
    const QByteArray all = name.toUtf8() + '\n' + QByteArray::number(key.stream) + '\n' + QByteArray::number(static_cast<qulonglong>(size)) + '\n' +
                           QByteArray::number(time);
    return folder / (QCryptographicHash::hash(all, QCryptographicHash::Sha256).toHex().toStdString() + ending);
}

bool load(const std::filesystem::path& place, Waveforms::Shape& shape) {
    QFile file(place);
    if (!file.open(QIODevice::ReadOnly) || file.size() > largest) return false;
    const QByteArray all = file.readAll();
    Header header;
    if (all.size() < static_cast<qsizetype>(sizeof header) + mark) return false;
    const QByteArrayView body = QByteArrayView(all).first(all.size() - mark);
    if (QCryptographicHash::hash(body, QCryptographicHash::Sha256) != QByteArrayView(all).last(mark)) return false;
    std::memcpy(&header, body.data(), sizeof header);
    constexpr std::size_t pair = sizeof(std::pair<float, float>);
    const auto rest = static_cast<std::uint64_t>(body.size()) - sizeof header;
    if (std::memcmp(header.kind, Header{}.kind, sizeof header.kind) != 0 || header.values == 0 || header.values > rest || (rest - header.values) % pair != 0 ||
        (rest - header.values) / pair != header.tenths) return false;
    const char* from = body.data() + sizeof header;
    shape.first = header.first;
    shape.firstTenth = header.firstTenth;
    shape.values.resize(header.values);
    std::memcpy(shape.values.data(), from, header.values);
    shape.tenths.resize(header.tenths);
    for (std::size_t i = 0; i < shape.tenths.size(); ++i) {
        std::memcpy(&shape.tenths[i].first, from + header.values + i * pair, sizeof(float));
        std::memcpy(&shape.tenths[i].second, from + header.values + i * pair + sizeof(float), sizeof(float));
    }
    shape.ready.store(shape.values.size(), std::memory_order_release);
    file.close();
    if (file.open(QIODevice::ReadWrite)) file.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime); // used now, so it goes later
    return true;
}

// A failure only means that the file is read again the next time.
void keep(const std::filesystem::path& place, const Waveforms::Shape& shape) {
    Header header;
    header.first = shape.first;
    header.firstTenth = shape.firstTenth;
    header.values = shape.values.size();
    header.tenths = shape.tenths.size();
    QByteArray all(reinterpret_cast<const char*>(&header), sizeof header);
    all.append(reinterpret_cast<const char*>(shape.values.data()), static_cast<qsizetype>(shape.values.size()));
    for (const auto& [left, right] : shape.tenths) {
        all.append(reinterpret_cast<const char*>(&left), sizeof left);
        all.append(reinterpret_cast<const char*>(&right), sizeof right);
    }
    all.append(QCryptographicHash::hash(all, QCryptographicHash::Sha256));
    std::error_code error;
    std::filesystem::create_directories(place.parent_path(), error);
    QSaveFile file(QString::fromStdWString(place.wstring()));
    if (all.size() > largest || !file.open(QIODevice::WriteOnly) || file.write(all) != all.size() || !file.commit()) return;
    Waveforms::tidy(place.parent_path(), Waveforms::mostStored);
}

} // namespace

std::filesystem::path& Waveforms::store() {
    static std::filesystem::path folder;
    return folder;
}

void Waveforms::tidy(const std::filesystem::path& folder, std::uintmax_t most) {
    struct Stored {
        qint64 time;
        std::uintmax_t size;
        std::filesystem::path place;
    };
    std::vector<Stored> all;
    std::uintmax_t sum = 0;
    std::error_code error;
    for (std::filesystem::directory_iterator at(folder, error), end; !error && at != end; at.increment(error)) {
        if (at->path().extension() != ending) continue;
        std::error_code gone;
        const auto size = at->file_size(gone);
        if (gone) continue;
        all.push_back({changed(at->path()), size, at->path()});
        sum += size;
    }
    std::ranges::sort(all, {}, &Stored::time);
    for (auto old = all.begin(); old != all.end() && sum > most; ++old)
        if (std::filesystem::remove(old->place, error)) sum -= old->size;
}

double Waveforms::Shape::peak(double from, double to) const {
    const auto count = static_cast<double>(ready.load(std::memory_order_acquire));
    if (count == 0) return 0;
    // Also in range for a moment far outside.
    const auto place = [&](double seconds) { return std::clamp(seconds * perSecond - static_cast<double>(first), 0., count); };
    const auto low = static_cast<std::size_t>(std::floor(place(from))), high = static_cast<std::size_t>(std::ceil(place(to)));
    std::uint8_t most = 0;
    for (std::size_t i = low; i < high; ++i) most = std::max(most, values[i]);
    return most / 255.;
}

bool Waveforms::Shape::whole() const {
    const auto count = ready.load(std::memory_order_acquire);
    return count && count == values.size(); // the size is set before the first value is ready
}

Waveforms::~Waveforms() { clear(); }

std::shared_ptr<const Waveforms::Shape> Waveforms::of(const Key& key) {
    const std::lock_guard lock(mutex_);
    auto& shape = shapes_[key];
    if (shape) return shape;
    shape = std::make_shared<Shape>();
    jobs_.push_back({key, shape, stop_.get_token(), store()});
    busy_ = true;
    if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token stop) { work(stop); });
    added_.notify_one();
    return shape;
}

void Waveforms::clear() {
    const std::lock_guard lock(mutex_);
    stop_.request_stop();
    stop_ = std::stop_source{};
    jobs_.clear();
    shapes_.clear();
}

bool Waveforms::settled() const {
    const std::lock_guard lock(mutex_);
    return !busy_;
}

void Waveforms::work(std::stop_token end) {
    MediaProcess media(mediaServices());
    const auto open = soundFrom(media);
    while (true) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            if (jobs_.empty()) {
                busy_ = false;
                lock.unlock();
                media.close();
                lock.lock();
            }
            if (!added_.wait(lock, end, [&] { return !jobs_.empty(); })) return;
            // The stored ones first: they take a moment, and reading a recording minutes.
            const auto next = std::ranges::find(jobs_, false, &Job::looked);
            const auto taken = next == jobs_.end() ? jobs_.begin() : next;
            job = std::move(*taken);
            jobs_.erase(taken);
        }
        const auto place = placeOf(job.store, job.key);
        if (!job.looked) {
            job.looked = true;
            if (!place.empty() && load(place, *job.shape)) {
                Q_EMIT grown();
                continue;
            }
            const std::lock_guard lock(mutex_);
            if (!job.stop.stop_requested()) jobs_.push_back(std::move(job));
            continue;
        }
        const auto source = open(job.key.file, job.key.stream, job.stop);
        if (!source) continue;
        SoundSource& sound = **source;
        const std::int64_t rate = sound.rate(), start = sound.start(), length = sound.end() - start;
        if (rate <= 0 || length <= 0) continue;
        const auto valueAt = [&](std::int64_t sample) { return floor(Rational{sample} * Rational{perSecond} / Rational{rate}); };
        Shape& shape = *job.shape;
        try {
            shape.first = valueAt(start);
            shape.values.resize(static_cast<std::size_t>(valueAt(start + length - 1) - shape.first + 1));
            // Counted from a whole second before the start, so that no division rounds up.
            const std::int64_t second = floor(Rational{start} / Rational{rate}), origin = second * rate, offset = shape.first - second * perSecond;
            const std::int64_t most = rate * 10;
            constexpr int each = perSecond / 10;
            shape.firstTenth = floor(Rational{shape.first} / Rational{each});
            std::vector<std::pair<double, double>> squares(static_cast<std::size_t>(floor(Rational{valueAt(start + length - 1)} / Rational{each}) - shape.firstTenth + 1));
            const auto lead = static_cast<std::size_t>(shape.first - shape.firstTenth * each);
            std::optional<LoudnessFilter> filter;
            for (std::int64_t at = start; at < start + length && !job.stop.stop_requested();) {
                const auto count = static_cast<int>(std::min(most, start + length - at));
                const auto block = sound.read(at, count, job.stop);
                if (!block) break;
                const float* sample = block->samples.data();
                if (!filter) filter.emplace(static_cast<int>(rate), block->channels);
                for (int i = 0; i < count; ++i) {
                    const auto [left, right] = filter->next(sample);
                    float peak = 0;
                    for (int c = 0; c < block->channels; ++c) peak = std::max(peak, std::abs(*sample++));
                    const auto index = static_cast<std::size_t>(((at + i - origin) * perSecond) / rate - offset);
                    auto& [sumLeft, sumRight] = squares[(index + lead) / each];
                    sumLeft += left;
                    sumRight += right;
                    auto& value = shape.values[index];
                    value = std::max(value, static_cast<std::uint8_t>(std::lround(255 * std::sqrt(std::min(peak, 1.f)))));
                }
                at += count;
                // The last value can still grow, so it waits for the next part.
                const bool whole = at == start + length;
                if (whole)
                    for (const auto& [left, right] : squares)
                        shape.tenths.emplace_back(static_cast<float>(left * 10 / static_cast<double>(rate)), static_cast<float>(right * 10 / static_cast<double>(rate)));
                shape.ready.store(whole ? shape.values.size() : static_cast<std::size_t>(valueAt(at) - shape.first), std::memory_order_release);
                Q_EMIT grown();
            }
            // Not if a recorder still writes the file.
            if (shape.whole() && !place.empty() && placeOf(job.store, job.key) == place) keep(place, shape);
        } catch (const std::exception&) {
            continue; // absurd times or no memory: the clip stays plain
        }
    }
}

} // namespace librestory
