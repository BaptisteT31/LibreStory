// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/leveler.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "engine/audio/loudness.hpp"

namespace librestory {

double leveled(double level, double share, double usual) {
    const double missing = usual - level;
    if (!std::isfinite(missing)) return 0; // silence
    if (missing <= 0) return share * std::max(missing, -24.);
    return share * std::min(missing, 12.) * std::clamp((30 - missing) / 10, 0., 1.);
}

namespace {

// Weights from the middle to one side. All of them together are 1.
std::vector<double> hann(std::int64_t half) {
    std::vector<double> weights;
    for (std::int64_t i = 0; i < half; ++i)
        weights.push_back((1 + std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(half))) / 2 / static_cast<double>(half));
    return weights;
}

} // namespace

std::vector<double> leveledTenths(const std::vector<double>& tenths, double share, double usual) {
    // Each value with half of its neighbors, except those below a limit.
    const auto near = [](const std::vector<double>& values, std::size_t i, double least) {
        double sum = 0, weights = 0;
        for (const auto& [at, weight] : {std::pair{i ? i - 1 : 0, 1.}, {i, 2.}, {std::min(i + 1, values.size() - 1), 1.}}) {
            if (values[at] < least) continue;
            sum += weight * values[at];
            weights += weight;
        }
        return sum / weights;
    };
    std::vector<double> levels, change;
    for (std::size_t i = 0; i < tenths.size(); ++i) levels.push_back(leveled(10 * std::log10(near(tenths, i, near(tenths, i, 0) / 10)) - .691, share, usual));
    for (std::size_t i = 0; i < tenths.size(); ++i) change.push_back(near(levels, i, -1000));
    for (std::size_t i = 0; i < change.size(); ++i) change[i] = tenths[i] * std::pow(10, change[i] / 10);
    return change;
}

std::vector<double> Leveler::gains(std::int64_t first, std::int64_t count, double share, double usual, Powers& known, const Heard& heard) const {
    const auto down = [](std::int64_t value, std::int64_t by) { return value >= 0 ? value / by : -((by - 1 - value) / by); };
    const auto cell = [&](std::int64_t sample) { return down(sample, grid_); };
    const std::int64_t low = cell(first), high = cell(first + count - 1) + 1; // points around the samples
    // Mean square of each hundredth of a second that a level needs.
    const std::int64_t from = low - smooth - wide, to = high + smooth + wide;
    std::vector<double> power;
    for (std::int64_t b = down(from, block); b * block < to; ++b) {
        const auto [place, added] = known.try_emplace(b);
        if (added) {
            LoudnessFilter ear(rate_, 2);
            const auto sound = heard((b * block - warm) * grid_, (b + 1) * block * grid_);
            const float* sample = sound.data();
            for (std::int64_t g = -warm; g < block; ++g) {
                double sum = 0;
                for (std::int64_t i = 0; i < grid_; ++i, sample += 2) {
                    const auto [left, right] = ear.next(sample);
                    sum += left + right;
                }
                if (g >= 0) place->second[static_cast<std::size_t>(g)] = sum / static_cast<double>(grid_);
            }
        }
        for (std::int64_t g = 0; g < block; ++g)
            if (b * block + g >= from && b * block + g < to) power.push_back(place->second[static_cast<std::size_t>(g)]);
    }
    const auto slowly = hann(smooth + 1);
    std::vector<double> change;
    for (std::int64_t g = low - smooth; g <= high + smooth; ++g) {
        const auto mean = [&](double least) {
            double sum = 0, weights = 0;
            for (std::int64_t i = -wide; i < wide; ++i) {
                const double value = power[static_cast<std::size_t>(g + i - from)];
                if (value < least) continue;
                const double weight = 1 + std::cos(std::numbers::pi * (static_cast<double>(i) + .5) / static_cast<double>(wide));
                sum += weight * value;
                weights += weight;
            }
            return sum / weights;
        };
        // Without what is 10 dB below the mean. Otherwise the end of each word would look
        // like a quiet word, and the pause after it would be raised.
        change.push_back(leveled(10 * std::log10(mean(mean(0) / 10)) - .691, share, usual));
    }
    std::vector<double> factor;
    for (std::int64_t g = 0; g <= high - low; ++g) {
        double sum = 0;
        for (std::int64_t i = -smooth; i <= smooth; ++i) sum += slowly[static_cast<std::size_t>(std::abs(i))] * change[static_cast<std::size_t>(g + smooth + i)];
        factor.push_back(std::pow(10, sum / 20));
    }
    std::vector<double> out;
    for (std::int64_t n = 0; n < count; ++n) {
        const std::int64_t at = cell(first + n);
        const double part = static_cast<double>(first + n - at * grid_) / static_cast<double>(grid_);
        const double* const points = factor.data() + (at - low);
        out.push_back(points[0] + (points[1] - points[0]) * part);
    }
    return out;
}

} // namespace librestory
