// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/equalizer.hpp"

#include <cmath>

namespace librestory {

Equalizer::Equalizer(int rate) : bass_(rate, 200) {
    if (rate > 2 * 1000) middle_.emplace(rate, 1000);
    if (rate > 2 * 5000) treble_.emplace(rate, 5000);
}

std::vector<float> Equalizer::apply(const float* input, std::int64_t first, std::int64_t count, const Tone& tone) const {
    const auto more = [](std::int64_t decibels) { return std::pow(10, static_cast<double>(decibels) / 20) - 1; };
    // With what lies above 200, 1000 and 5000 Hz, written b, m and t, the result is
    // x + bass (x - b) + clarity (m - t) + treble t.
    const double bass = more(tone.bass), clarity = more(tone.clarity), treble = more(tone.treble);
    const float* const middle = input + reach() * 2;
    std::vector<double> sum(static_cast<std::size_t>(count) * 2);
    for (std::size_t i = 0; i < sum.size(); ++i) sum[i] = (1 + bass) * static_cast<double>(middle[i]);
    const auto add = [&](const LowCut& above, double share) {
        if (share == 0) return;
        const auto part = above.apply(middle - above.reach() * 2, first, count);
        for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += share * static_cast<double>(part[i]);
    };
    add(bass_, -bass);
    if (middle_) add(*middle_, clarity);
    if (treble_) add(*treble_, treble - clarity);
    return {sum.begin(), sum.end()};
}

} // namespace librestory
