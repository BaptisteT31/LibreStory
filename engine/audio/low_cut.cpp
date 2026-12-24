// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/low_cut.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace librestory {

// The low part changes slowly, so it is only computed at some samples, which are
// multiples of the grid in the file, and interpolated between them. That makes the
// work the same for every frequency.
LowCut::LowCut(int rate, int hz)
    : grid_(std::max(1, rate / (24 * hz))), half_(static_cast<std::int64_t>(std::ceil(2.75 * rate / hz))), between_(static_cast<std::size_t>(grid_)) {
    // Windowed sinc with a Blackman window.
    double sum = 0;
    for (std::int64_t i = 0; i <= half_; ++i) {
        const double x = 2 * std::numbers::pi * hz * static_cast<double>(i) / rate, turn = std::numbers::pi * static_cast<double>(i) / static_cast<double>(half_ + 1);
        low_.push_back((i ? std::sin(x) / x : 1) * (.42 + .5 * std::cos(turn) + .08 * std::cos(2 * turn)));
        sum += (i ? 2 : 1) * low_.back();
    }
    for (double& weight : low_) weight /= sum;
    // Polynomial through three points on each side.
    for (std::size_t r = 0; r < between_.size(); ++r) {
        const double x = static_cast<double>(r) / static_cast<double>(grid_);
        for (int i = 0; i < 6; ++i) {
            double weight = 1;
            for (int k = 0; k < 6; ++k)
                if (k != i) weight *= (x - (k - 2)) / (i - k);
            between_[r][static_cast<std::size_t>(i)] = weight;
        }
    }
}

std::vector<float> LowCut::apply(const float* input, std::int64_t first, std::int64_t count) const {
    const auto cell = [&](std::int64_t sample) { return sample >= 0 ? sample / grid_ : -((grid_ - 1 - sample) / grid_); };
    const std::int64_t low = cell(first) - 2, high = cell(first + count - 1) + 3;
    std::vector<double> slow(static_cast<std::size_t>(high - low + 1) * 2);
    for (std::int64_t g = low; g <= high; ++g) {
        const float* middle = input + (g * grid_ - first + reach()) * 2;
        // Both sides together, which is twice as fast.
        double left = low_[0] * static_cast<double>(middle[0]), right = low_[0] * static_cast<double>(middle[1]);
        for (std::int64_t i = 1; i <= half_; ++i) {
            const double weight = low_[static_cast<std::size_t>(i)];
            const float *const before = middle - i * 2, *const after = middle + i * 2;
            left += weight * (static_cast<double>(before[0]) + static_cast<double>(after[0]));
            right += weight * (static_cast<double>(before[1]) + static_cast<double>(after[1]));
        }
        slow[static_cast<std::size_t>(g - low) * 2] = left;
        slow[static_cast<std::size_t>(g - low) * 2 + 1] = right;
    }
    std::vector<float> out(static_cast<std::size_t>(count) * 2);
    for (std::int64_t n = 0; n < count; ++n) {
        const std::int64_t at = cell(first + n);
        const auto& weights = between_[static_cast<std::size_t>(first + n - at * grid_)];
        const double* points = slow.data() + (at - 2 - low) * 2;
        for (int c = 0; c < 2; ++c) {
            double sum = 0;
            for (int i = 0; i < 6; ++i) sum += weights[static_cast<std::size_t>(i)] * points[i * 2 + c];
            out[static_cast<std::size_t>(n * 2 + c)] = static_cast<float>(static_cast<double>(input[(n + reach()) * 2 + c]) - sum);
        }
    }
    return out;
}

} // namespace librestory
