// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/reverb.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace librestory {

Reverb::Reverb(int rate, Room room) : reach_(reach(rate)) {
    for (std::size_t i = 0; i < parts_.size(); ++i)
        parts_[i].width = std::max<std::int64_t>(1, std::llround((1 << i) * rate / 48000.));
    if (room == Room::Echo) {
        for (int k = 1; k <= 5; ++k)
            for (auto& side : parts_[static_cast<std::size_t>(std::min(k - 1, 3))].sides)
                side.push_back({rate * 3LL * k / 10, static_cast<float>(std::pow(.5, k))});
        return;
    }
    // One repeat at a random place in each 1/1500 s, up or down. It sounds as even as noise.
    // std::mt19937 gives the same numbers everywhere, its distributions do not.
    const double lasts = room == Room::Hall ? 1.5 : .3, begins = room == Room::Hall ? .02 : .004, each = 1 / 1500.;
    std::mt19937 random(1);
    for (std::size_t side = 0; side < 2; ++side) {
        double power = 0;
        for (double at = begins; at + each <= lasts; at += each) {
            const std::uint32_t dice = random();
            const double when = at + each * (dice >> 1) / 2147483648.;
            const double loud = std::pow(10, -3 * when / lasts) * (dice & 1 ? 1 : -1); // 60 dB lower at the end
            power += loud * loud;
            parts_[static_cast<std::size_t>(std::min(3., 4 * when / lasts))].sides[side].push_back({std::llround(when * rate), static_cast<float>(loud)});
        }
        for (Part& part : parts_)
            for (Repeat& repeat : part.sides[side]) repeat.loud /= static_cast<float>(std::sqrt(power));
    }
}

std::vector<float> Reverb::apply(const float* input, std::int64_t count) const {
    std::vector<float> out(static_cast<std::size_t>(count) * 2);
    std::vector<float> dull(static_cast<std::size_t>(reach_ + count));
    constexpr std::int64_t block = 2048; // stays in the cache
    std::array<float, block> sum;
    for (std::size_t side = 0; side < 2; ++side) {
        for (const Part& part : parts_) {
            if (part.sides[side].empty()) continue;
            const float share = 1 / static_cast<float>(part.width);
            // Repeats are sorted by time, and only what they need is made dull.
            const std::int64_t begin = reach_ - part.sides[side].back().after, end = reach_ - part.sides[side].front().after + count;
            std::fill(dull.begin() + begin, dull.begin() + end, 0.f);
            for (std::int64_t k = 0; k < part.width; ++k) {
                const float* source = input + static_cast<std::int64_t>(side) - k * 2;
                for (std::int64_t i = begin; i < end; ++i) dull[static_cast<std::size_t>(i)] += share * source[i * 2];
            }
            for (std::int64_t from = 0; from < count; from += block) {
                const std::int64_t length = std::min(block, count - from);
                sum.fill(0);
                for (const Repeat& repeat : part.sides[side]) {
                    const float* source = dull.data() + reach_ + from - repeat.after;
                    for (std::int64_t i = 0; i < length; ++i) sum[static_cast<std::size_t>(i)] += repeat.loud * source[i];
                }
                for (std::int64_t i = 0; i < length; ++i) out[static_cast<std::size_t>(from + i) * 2 + side] += sum[static_cast<std::size_t>(i)];
            }
        }
    }
    return out;
}

} // namespace librestory
