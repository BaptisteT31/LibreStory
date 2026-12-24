// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/denoiser.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace librestory {
namespace {

std::int64_t down(std::int64_t value, std::int64_t by) { return value >= 0 ? value / by : -((by - 1 - value) / by); }

// How far the mean of a steady noise is above the quietest moment that is found.
constexpr double above = 2.6;

} // namespace

Denoiser::Denoiser(int rate)
    : size_(static_cast<std::int64_t>(std::bit_ceil(static_cast<unsigned>(std::max(rate / 32, 16))))), hop_(size_ / 4) {
    for (std::int64_t i = 0; i < size_; ++i) {
        const double turn = 2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(size_);
        window_.push_back(std::sqrt((1 - std::cos(turn)) / 2)); // used twice, and then four of them add up to 2
    }
    for (std::int64_t half = 1; half < size_; half *= 2)
        for (std::int64_t k = 0; k < half; ++k) {
            const double turn = std::numbers::pi * static_cast<double>(k) / static_cast<double>(half);
            cos_.push_back(std::cos(turn));
            sin_.push_back(-std::sin(turn));
        }
}

void Denoiser::transform(Spectrum& s, bool back) const {
    const auto size = static_cast<std::size_t>(size_);
    for (std::size_t i = 1, j = 0; i < size; ++i) {
        std::size_t bit = size >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(s.re[i], s.re[j]);
            std::swap(s.im[i], s.im[j]);
        }
    }
    const double sign = back ? -1 : 1;
    for (std::size_t half = 1; half < size; half *= 2)
        for (std::size_t from = 0; from < size; from += 2 * half) {
            const double *const c = &cos_[half - 1], *const d = &sin_[half - 1];
            double *const ar = &s.re[from], *const ai = &s.im[from], *const br = ar + half, *const bi = ai + half;
            for (std::size_t k = 0; k < half; ++k) {
                const double re = br[k] * c[k] - bi[k] * sign * d[k], im = br[k] * sign * d[k] + bi[k] * c[k];
                br[k] = ar[k] - re;
                bi[k] = ai[k] - im;
                ar[k] += re;
                ai[k] += im;
            }
        }
}

Denoiser::Spectrum Denoiser::step(const float* input, std::int64_t inputFirst, std::int64_t index) const {
    Spectrum s{std::vector<double>(window_.size()), std::vector<double>(window_.size())};
    const float* sample = input + (index * hop_ - size_ / 2 - inputFirst) * 2;
    for (std::size_t i = 0; i < window_.size(); ++i, sample += 2) {
        s.re[i] = static_cast<double>(sample[0]) * window_[i];
        s.im[i] = static_cast<double>(sample[1]) * window_[i];
    }
    transform(s, false);
    return s;
}

std::vector<double> Denoiser::powers(const Spectrum& s) const {
    const std::size_t size = window_.size(), count = size / 2 + 1;
    std::vector<double> one(count), out(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t other = (size - i) % size;
        one[i] = (s.re[i] * s.re[i] + s.im[i] * s.im[i] + s.re[other] * s.re[other] + s.im[other] * s.im[other]) / 2;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t before = i ? i - 1 : 1, after = i + 1 < count ? i + 1 : count - 2;
        out[i] = (one[before] + 2 * one[i] + one[after]) / 4;
    }
    return out;
}

std::vector<float> Denoiser::apply(const float* input, std::int64_t first, std::int64_t count, double decibels, Floors& known) const {
    const std::int64_t inputFirst = first - reach();
    const auto bins = window_.size() / 2 + 1;
    // The steps that touch the samples, and the blocks around those.
    const std::int64_t low = down(first - size_ / 2, hop_), high = down(first + count + size_ / 2, hop_) + 1;
    const std::int64_t firstBlock = down(low - block / 2, block), lastBlock = down(high - block / 2, block) + 1;
    constexpr float none = std::numeric_limits<float>::infinity();
    for (std::int64_t b = firstBlock - wide; b <= lastBlock + wide; ++b) {
        const auto [place, added] = known.try_emplace(b);
        if (!added) continue;
        place->second.assign(bins, none);
        std::vector<std::vector<double>> steps;
        for (std::int64_t k = b * block - slow; k < (b + 1) * block + slow; ++k) {
            steps.push_back(powers(step(input, inputFirst, k)));
            double all = 0;
            for (const double power : steps.back()) all += power;
            if (all < 1e-9) steps.back().clear(); // digital silence, also outside the file, is quieter than any room
        }
        std::vector<double> sum(bins);
        std::int64_t there = 0;
        const auto turn = [&](std::size_t i, int sign) {
            if (steps[i].empty()) return;
            there += sign;
            for (std::size_t f = 0; f < bins; ++f) sum[f] += sign * steps[i][f];
        };
        constexpr auto span = static_cast<std::size_t>(2 * slow + 1);
        for (std::size_t i = 0; i < steps.size(); ++i) {
            turn(i, 1);
            if (i >= span) turn(i - span, -1);
            if (there == static_cast<std::int64_t>(span))
                for (std::size_t f = 0; f < bins; ++f) place->second[f] = std::min(place->second[f], static_cast<float>(std::max(0., sum[f]) / static_cast<double>(span)));
        }
    }
    std::vector<std::vector<double>> floors; // of blocks firstBlock to lastBlock
    for (std::int64_t b = firstBlock; b <= lastBlock; ++b) {
        std::vector<float> least(bins, none);
        for (std::int64_t near = b - wide; near <= b + wide; ++near) {
            const auto& one = known.at(near);
            for (std::size_t f = 0; f < bins; ++f) least[f] = std::min(least[f], one[f]);
        }
        auto& noise = floors.emplace_back(bins);
        for (std::size_t f = 0; f < bins; ++f) noise[f] = least[f] == none ? 0 : above * static_cast<double>(least[f]);
    }

    const double least = std::pow(10, -decibels / 20);
    std::vector<Spectrum> spectra;
    std::vector<std::vector<double>> steps;
    for (std::int64_t k = low - quick; k <= high + quick; ++k) {
        spectra.push_back(step(input, inputFirst, k));
        steps.push_back(powers(spectra.back()));
    }
    std::vector<double> sound(static_cast<std::size_t>(count) * 2);
    for (std::int64_t k = low; k <= high; ++k) {
        const auto at = static_cast<std::size_t>(k - low + quick);
        const double place = (static_cast<double>(k) + .5) / static_cast<double>(block) - .5;
        const auto before = std::clamp<std::size_t>(static_cast<std::size_t>(std::floor(place) - static_cast<double>(firstBlock)), 0, floors.size() - 2);
        const double share = std::clamp(place - static_cast<double>(firstBlock) - static_cast<double>(before), 0., 1.);
        Spectrum& s = spectra[at];
        for (std::size_t f = 0; f < bins; ++f) {
            double power = 0;
            for (std::size_t i = at - quick; i <= at + quick; ++i) power += steps[i][f];
            power /= 2 * quick + 1;
            const double noise = floors[before][f] + (floors[before + 1][f] - floors[before][f]) * share;
            // The noise itself, up to 3 dB above its mean, gets lower. What is 10 dB above stays.
            if (power >= 10 * noise) continue;
            const double gain = power <= 2 * noise ? least : least + (1 - least) * std::log(power / (2 * noise)) / std::log(5.);
            s.re[f] *= gain;
            s.im[f] *= gain;
            if (f && f + 1 < bins) {
                s.re[window_.size() - f] *= gain;
                s.im[window_.size() - f] *= gain;
            }
        }
        transform(s, true);
        const std::int64_t start = k * hop_ - size_ / 2;
        for (std::int64_t i = std::max<std::int64_t>(0, first - start); i < size_ && start + i < first + count; ++i) {
            const auto from = static_cast<std::size_t>(i), to = static_cast<std::size_t>(start + i - first) * 2;
            const double weight = window_[from] / (2 * static_cast<double>(size_));
            sound[to] += s.re[from] * weight;
            sound[to + 1] += s.im[from] * weight;
        }
    }
    return {sound.begin(), sound.end()};
}

} // namespace librestory
