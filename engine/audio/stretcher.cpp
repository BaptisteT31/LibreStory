// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/stretcher.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>

namespace librestory {

std::int64_t Stretcher::centre(std::int64_t piece) const {
    if (!ramp_) return floor(Rational{piece * hop_} * speed_);
    double seconds = static_cast<double>(piece * hop_) / rate_;
    if (seconds * ramp_->gain < 0) seconds = 0; // before it began to move
    return static_cast<std::int64_t>(std::floor((ramp_->still + ramp_->gain * seconds * seconds / 2) * rate_));
}

std::pair<std::int64_t, std::int64_t> Stretcher::needs(std::int64_t block) const {
    return {centre((block - 1) * each) - hop_ - 2 * search_, centre((block + 1) * each) + hop_ + 2 * search_};
}

std::vector<float> Stretcher::block(std::int64_t block, const std::vector<float>& file) const {
    const std::int64_t origin = needs(block).first;
    std::vector<double> mono(file.size() / 2);
    for (std::size_t i = 0; i < mono.size(); ++i) mono[i] = static_cast<double>(file[i * 2]) + static_cast<double>(file[i * 2 + 1]);
    const auto from = [&](std::int64_t sample) { return mono.data() + (sample - origin); };
    // Never one of the first pieces of a block, so that those of the chain before it that
    // are moved, and the first one of the next block, belong to this block alone.
    const auto quietest = [&](std::int64_t b) {
        std::int64_t best = b * each + approach + 1;
        double least = std::numeric_limits<double>::infinity();
        for (std::int64_t piece = best; piece < (b + 1) * each; ++piece) {
            double sum = 0;
            const double* at = from(centre(piece) - hop_);
            for (std::int64_t i = 0; i < 2 * hop_; ++i) sum += at[i] * at[i];
            if (sum < least) {
                least = sum;
                best = piece;
            }
        }
        return best;
    };
    const std::int64_t first = block * each, last = first + each, again = quietest(block);
    std::vector<std::int64_t> places; // of the pieces from `first` to `last`
    // Where a piece goes on best after the one that was taken at `place`.
    const auto next = [&](std::int64_t place, std::int64_t middle, bool near) {
        const double* const wanted = from(place);
        const auto match = [&](std::int64_t shift) {
            const double* const offered = from(middle + shift - hop_);
            double product = 0, power = 0;
            for (std::int64_t n = 0; n < hop_; n += 4) { // enough to compare voices
                product += wanted[n] * offered[n];
                power += offered[n] * offered[n];
            }
            return power > 0 ? product / std::sqrt(power) : 0;
        };
        // From the middle outward, so that silence moves nothing.
        std::vector<std::pair<double, std::int64_t>> matches;
        for (std::int64_t shift = 0; shift <= search_; shift += 4) {
            matches.emplace_back(match(shift), shift);
            if (shift) matches.emplace_back(match(-shift), -shift);
        }
        const double most = std::ranges::max_element(matches, {}, &std::pair<double, std::int64_t>::first)->first;
        auto [best, found] = *std::ranges::find_if(matches, [&](const auto& m) { return m.first >= (near && most > 0 ? .9 * most : most); });
        // Up to the top of this match.
        for (const std::int64_t step : {4, 1})
            for (bool higher = true; higher;) {
                higher = false;
                for (const std::int64_t shift : {found - step, found + step}) {
                    if (std::abs(shift) > search_) continue;
                    if (const double value = match(shift); value > best) {
                        best = value;
                        found = shift;
                        higher = true;
                        break;
                    }
                }
            }
        return middle + found;
    };
    const std::int64_t begin = quietest(block - 1);
    std::int64_t place = 0;
    for (std::int64_t piece = begin; piece <= last; ++piece) {
        const std::int64_t middle = centre(piece);
        if (piece == again) {
            // The new chain has its own place. The old one moves there bit by bit.
            const std::int64_t off = middle - next(place, middle, true);
            for (std::int64_t i = 1; i <= approach; ++i) places[places.size() - static_cast<std::size_t>(approach + 1 - i)] += off * i / (approach + 1);
            place = middle;
        } else {
            place = piece == begin ? middle : next(place, middle, false);
        }
        if (piece >= first) places.push_back(place);
    }
    std::vector<float> out(static_cast<std::size_t>(length()) * 2);
    std::vector<double> rise(static_cast<std::size_t>(hop_));
    for (std::size_t i = 0; i < rise.size(); ++i) rise[i] = .5 - .5 * std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(hop_));
    for (std::size_t piece = 0; piece + 1 < places.size(); ++piece) {
        const float* const leaving = file.data() + (places[piece] - origin) * 2;
        const float* const entering = file.data() + (places[piece + 1] - hop_ - origin) * 2;
        float* const to = out.data() + piece * static_cast<std::size_t>(hop_) * 2;
        for (std::size_t i = 0; i < rise.size() * 2; ++i)
            to[i] = static_cast<float>(static_cast<double>(leaving[i]) + (static_cast<double>(entering[i]) - static_cast<double>(leaving[i])) * rise[i / 2]);
    }
    return out;
}

} // namespace librestory
