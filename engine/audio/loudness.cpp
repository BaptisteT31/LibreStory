// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/loudness.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace librestory {

// ponytail: the reader gives a channel count, not a layout. Six and eight
// channels are taken in the usual order, others keep their first two.
std::pair<double, double> stereoWeights(int channel, int channels) {
    if (channels == 1) return {1, 1};
    if (channels != 6 && channels != 8) return {channel == 0, channel == 1};
    constexpr double side = std::numbers::sqrt2 / 2;
    const double scale = 1 / (1 + side * (channels == 6 ? 2 : 3)); // cannot clip
    switch (channel) {
    case 0: return {scale, 0};
    case 1: return {0, scale};
    case 2: return {side * scale, side * scale};
    case 3: return {0, 0}; // low frequency effects
    default: return channel % 2 ? std::pair{0., side * scale} : std::pair{side * scale, 0.};
    }
}

// The standard lists coefficients for 48 kHz only. These are the analog filters
// behind them, so every rate gives the same curve.
LoudnessFilter::LoudnessFilter(int rate, int channels) {
    for (int c = 0; c < channels; ++c) weights_.push_back(stereoWeights(c, channels));
    {
        const double k = std::tan(std::numbers::pi * 1681.974450955533 / rate), q = 0.7071752369554196;
        const double high = std::pow(10, 3.999843853973347 / 20), band = std::pow(high, 0.4996667741545416);
        const double a0 = 1 + k / q + k * k;
        shelf_ = {(high + band * k / q + k * k) / a0, 2 * (k * k - high) / a0, (high - band * k / q + k * k) / a0,
                  2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
    }
    const double k = std::tan(std::numbers::pi * 38.13547087602444 / rate), q = 0.5003270373238773;
    const double a0 = 1 + k / q + k * k;
    high_ = {1, -2, 1, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
}

double LoudnessFilter::Stage::pass(double x, int side) {
    const double y = b0 * x + z1[side];
    z1[side] = b1 * x - a1 * y + z2[side];
    z2[side] = b2 * x - a2 * y;
    return y;
}

std::pair<double, double> LoudnessFilter::next(const float* samples) {
    // Far below any sound, so that silence does not end in slow tiny numbers.
    double left = 1e-15, right = 1e-15;
    for (const auto& [toLeft, toRight] : weights_) {
        const double sample = std::isfinite(*samples) ? *samples : 0;
        ++samples;
        left += toLeft * sample;
        right += toRight * sample;
    }
    left = high_.pass(shelf_.pass(left, 0), 0);
    right = high_.pass(shelf_.pass(right, 1), 1);
    return {left * left, right * right};
}

std::optional<double> integratedLoudness(const std::vector<double>& tenths) {
    if (tenths.empty()) return std::nullopt;
    // Blocks of 0.4 s that start every tenth. A shorter sound is one block.
    const std::size_t length = std::min<std::size_t>(4, tenths.size());
    std::vector<double> blocks;
    for (std::size_t i = 0; i + length <= tenths.size(); ++i) {
        double sum = 0;
        for (std::size_t j = 0; j < length; ++j) sum += tenths[i + j];
        blocks.push_back(sum / static_cast<double>(length));
    }
    const auto mean = [&](double gate) {
        double sum = 0;
        std::size_t count = 0;
        for (const double block : blocks)
            if (block > gate) {
                sum += block;
                ++count;
            }
        return count ? sum / static_cast<double>(count) : 0;
    };
    const double absolute = std::pow(10, (-70 + 0.691) / 10);
    const double loud = mean(absolute);
    if (loud <= 0) return std::nullopt;
    return -0.691 + 10 * std::log10(mean(std::max(absolute, loud / 10))); // 10 LU below
}

void LoudnessMeter::add(const std::vector<float>& samples) {
    for (std::size_t i = 0; i + 1 < samples.size(); i += 2) {
        const auto [left, right] = filter_.next(samples.data() + i);
        sum_ += left + right;
        if (++count_ < tenth_) continue;
        tenths_.push_back(sum_ / tenth_);
        sum_ = count_ = 0;
    }
}

} // namespace librestory
