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

// The same for stereo sound that comes in parts of any length.
class LoudnessMeter {
public:
    explicit LoudnessMeter(int rate) : filter_(rate, 2), tenth_(rate / 10) {}
    void add(const std::vector<float>& samples);
    std::optional<double> value() const { return integratedLoudness(tenths_); }

private:
    LoudnessFilter filter_;
    int tenth_, count_ = 0; // samples in a tenth, and in the one that is not complete
    double sum_ = 0;
    std::vector<double> tenths_;
};

} // namespace librestory
