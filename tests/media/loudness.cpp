// SPDX-License-Identifier: GPL-3.0-only
// Reference signals of EBU Tech 3341, made here, and the values that it demands.
#include "engine/audio/loudness.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>

#include "tests/check.hpp"

using namespace librestory;

namespace {

struct Part {
    double seconds, level; // of a sine at 1 kHz, in dB below full scale
};

std::optional<double> measure(int rate, int channels, const std::vector<Part>& parts, double hertz = 1000, int only = -1) {
    LoudnessFilter filter(rate, channels);
    std::vector<double> tenths;
    std::vector<float> samples(static_cast<std::size_t>(channels));
    std::int64_t n = 0;
    double sum = 0;
    for (const auto& [seconds, level] : parts) {
        const double peak = std::pow(10, level / 20);
        for (std::int64_t left = std::llround(seconds * rate); left > 0; --left) {
            const auto value = static_cast<float>(peak * std::sin(2 * std::numbers::pi * hertz * static_cast<double>(n) / rate));
            for (int c = 0; c < channels; ++c) samples[static_cast<std::size_t>(c)] = only < 0 || only == c ? value : 0;
            const auto [l, r] = filter.next(samples.data());
            sum += l + r;
            if (++n % (rate / 10) == 0) {
                tenths.push_back(sum / (rate / 10));
                sum = 0;
            }
        }
    }
    return integratedLoudness(tenths);
}

bool about(std::optional<double> value, double wanted, double within = 0.1) {
    if (value && std::abs(*value - wanted) <= within) return true;
    std::fprintf(stderr, "%f instead of %f\n", value.value_or(NAN), wanted);
    return false;
}

} // namespace

int main() {
    // Cases 1 to 5 of the minimum requirements.
    CHECK(about(measure(48000, 2, {{20, -23}}), -23));
    CHECK(about(measure(48000, 2, {{20, -33}}), -33));
    CHECK(about(measure(48000, 2, {{10, -36}, {60, -23}, {10, -36}}), -23));
    CHECK(about(measure(48000, 2, {{10, -72}, {10, -36}, {60, -23}, {10, -36}, {10, -72}}), -23));
    CHECK(about(measure(48000, 2, {{20, -26}, {20.1, -20}, {20, -26}}), -23));
    // The same curve at other rates, and what the mixer makes of other layouts.
    for (const int rate : {8000, 16000, 32000, 44100, 96000, 192000}) CHECK(about(measure(rate, 2, {{5, -23}}), -23));
    CHECK(about(measure(48000, 1, {{5, -23}}), -23)); // plays on both sides
    CHECK(about(measure(48000, 2, {{5, -23}}, 1000, 1), -26.01));
    CHECK(!measure(48000, 6, {{5, -23}}, 1000, 3)); // low frequency effects are not played
    // Low tones count less, high ones more. The values are those of FFmpeg's meter.
    CHECK(about(measure(48000, 2, {{5, -23}}, 25), -34.1, 0.2) && about(measure(48000, 2, {{5, -23}}, 10000), -19.7));
    CHECK(!measure(48000, 2, {{5, -200}}) && !measure(48000, 2, {{5, -75}}) && !integratedLoudness({}));
    CHECK(about(measure(48000, 2, {{0.2, -23}}), -23, 0.3)); // shorter than a block
}
