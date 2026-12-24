// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace librestory {

// Change in dB that brings a level toward the usual one of a recording. `share` is
// how much of the way, from 0 to 1. Loud parts lose up to 24 dB and quiet ones gain up
// to 12, but what is 20 to 30 dB below the usual level more and more stays as it is,
// because that is the room and not the voice.
double leveled(double level, double share, double usual);

// Evens out a voice that is sometimes close to the microphone and sometimes far. The
// level is that of 0.3 s and the change follows it over 0.2 s, both around the sample,
// so a loud word is lowered from its start. A sample depends only on its place in the file.
class Leveler {
public:
    explicit Leveler(int rate) : rate_(rate), grid_(rate / 100) {}
    // Samples that are needed before the first and after the last one.
    std::int64_t reach() const { return (wide + smooth + 1 + block + warm) * grid_; }
    // Mean squares of 0.2 s in 20 parts. They depend on their place in the file only, so
    // the next request can use them again.
    static constexpr std::int64_t block = 20;
    using Powers = std::map<std::int64_t, std::array<double, block>>;
    // The sound of [first, last) that levels are measured on, after other effects.
    using Heard = std::function<std::vector<float>(std::int64_t first, std::int64_t last)>;
    // One factor for each sample. Levels are in LUFS. Adds the missing powers.
    std::vector<double> gains(std::int64_t first, std::int64_t count, double share, double usual, Powers&, const Heard&) const;

private:
    static constexpr std::int64_t wide = 15, smooth = 10; // hundredths of a second on each side
    // The loudness filter remembers all that came before. It starts again at fixed places
    // in the file, early enough to have forgotten the start when it counts.
    static constexpr std::int64_t warm = 10;
    int rate_;
    std::int64_t grid_;
};

// About what a Leveler does to the mean squares of each tenth of a second, for a
// loudness on screen. They are left and right, or both added.
std::vector<double> leveledTenths(const std::vector<double>& tenths, double share, double usual);

} // namespace librestory
