// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/ducker.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace librestory {
namespace {

std::int64_t blockOf(std::int64_t sample, std::int64_t grid) { return sample >= 0 ? sample / grid : -((grid - 1 - sample) / grid); }

} // namespace

std::vector<double> Ducker::shares(std::int64_t first, std::int64_t count, const std::vector<float>& others) const {
    if (count <= 0) return {};
    const std::int64_t origin = first - before(); // of `others`
    // Points of the result, one at the start of each block, and what each of them needs.
    const std::int64_t from = blockOf(first, grid_), to = blockOf(first + count - 1, grid_) + 1;
    const std::int64_t held = from - smooth, heldEnd = to + smooth, heard = held - after_, heardEnd = heldEnd + before_;

    std::vector<double> powers;
    for (std::int64_t b = heard - wide; b <= heardEnd + wide; ++b) {
        double sum = 0;
        for (std::int64_t i = (b * grid_ - origin) * 2; i < ((b + 1) * grid_ - origin) * 2; ++i) {
            const auto value = static_cast<double>(others[static_cast<std::size_t>(i)]);
            sum += value * value;
        }
        powers.push_back(sum / static_cast<double>(grid_ * 2));
    }
    // From nothing at -50 dB to everything at -40 dB, between the noise of a room and a voice.
    std::vector<double> present;
    for (std::size_t b = wide; b + wide < powers.size(); ++b) {
        double sum = 0;
        for (std::size_t i = b - wide; i <= b + wide; ++i) sum += powers[i];
        present.push_back(sum > 0 ? std::clamp((10 * std::log10(sum / (2 * wide + 1)) + 50) / 10, 0., 1.) : 0);
    }
    std::vector<double> kept;
    for (auto at = present.begin(); at + after_ + before_ < present.end(); ++at) kept.push_back(*std::max_element(at, at + after_ + before_ + 1));
    std::vector<double> points;
    for (std::size_t p = 0; p + 2 * smooth < kept.size(); ++p) {
        double sum = 0, all = 0;
        for (std::size_t i = 0; i <= 2 * smooth; ++i) {
            const double weight = 1 - std::cos(2 * std::numbers::pi * static_cast<double>(i + 1) / (2 * smooth + 2));
            sum += weight * kept[p + i];
            all += weight;
        }
        points.push_back(sum / all);
    }
    std::vector<double> out(static_cast<std::size_t>(count));
    for (std::int64_t n = 0; n < count; ++n) {
        const std::int64_t block = blockOf(first + n, grid_);
        const auto p = static_cast<std::size_t>(block - from);
        const double part = static_cast<double>(first + n - block * grid_) / static_cast<double>(grid_);
        out[static_cast<std::size_t>(n)] = points[p] + (points[p + 1] - points[p]) * part;
    }
    return out;
}

} // namespace librestory
