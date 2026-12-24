// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <optional>
#include <utility>
#include <vector>

namespace librestory {

// Weight of a channel of a file in the left and in the right output of the mixer.
std::pair<double, double> stereoWeights(int channel, int channels);

// The filter of ITU-R BS.1770 that follows how loud the ear finds a frequency, on
// the stereo sound that the mixer makes of a file.
class LoudnessFilter {
public:
    LoudnessFilter(int rate, int channels);
    // Squares of the next filtered sample, left and right.
    std::pair<double, double> next(const float* samples);

private:
    struct Stage {
        double b0, b1, b2, a1, a2;
        double z1[2] = {}, z2[2] = {};
        double pass(double x, int side);
    };
    std::vector<std::pair<double, double>> weights_;
    Stage shelf_, high_;
};

// Integrated loudness in LUFS of a sound whose mean squares, left and right added,
// are given for each tenth of a second. Quiet parts do not count, as BS.1770-4 asks.
// Nothing for silence.
std::optional<double> integratedLoudness(const std::vector<double>& tenths);

} // namespace librestory
