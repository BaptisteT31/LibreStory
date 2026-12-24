// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/waveforms.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

#include "apps/desktop/media_service.hpp"
#include "engine/audio/loudness.hpp"

namespace librestory {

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
    jobs_.push_back({key, shape, stop_.get_token()});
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
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        const auto source = open(job.key.file, job.key.stream, job.stop);
        if (!source) continue;
        SoundSource& sound = **source;
        const std::int64_t rate = sound.rate(), start = sound.start(), length = sound.end() - start;
        if (rate <= 0 || length <= 0) continue;
        const auto place = [&](std::int64_t sample) { return floor(Rational{sample} * Rational{perSecond} / Rational{rate}); };
        Shape& shape = *job.shape;
        try {
            shape.first = place(start);
            shape.values.resize(static_cast<std::size_t>(place(start + length - 1) - shape.first + 1));
            // Counted from a whole second before the start, so that no division rounds up.
            const std::int64_t second = floor(Rational{start} / Rational{rate}), origin = second * rate, offset = shape.first - second * perSecond;
            const std::int64_t most = rate * 10;
            constexpr int each = perSecond / 10;
            shape.firstTenth = floor(Rational{shape.first} / Rational{each});
            std::vector<std::pair<double, double>> squares(static_cast<std::size_t>(floor(Rational{place(start + length - 1)} / Rational{each}) - shape.firstTenth + 1));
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
                shape.ready.store(whole ? shape.values.size() : static_cast<std::size_t>(place(at) - shape.first), std::memory_order_release);
                Q_EMIT grown();
            }
        } catch (const std::exception&) {
            continue; // absurd times or no memory: the clip stays plain
        }
    }
}

} // namespace librestory
