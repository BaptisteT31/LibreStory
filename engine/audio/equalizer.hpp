// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <optional>

#include "core/edit/model.hpp"
#include "engine/audio/low_cut.hpp"

namespace librestory {

// Raises or lowers three parts of a sound by the decibels of a Tone: below 200 Hz, from
// 1000 to 5000 Hz and above 5000 Hz. Each part begins and ends within about an octave
// on each side. Like LowCut, on which it is built, it does not shift the sound in time.
class Equalizer {
public:
    explicit Equalizer(int rate);
    // Samples that are needed before the first and after the last one.
    std::int64_t reach() const { return bass_.reach(); }
    // Stereo. The input begins at the sample `first` - reach().
    std::vector<float> apply(const float* input, std::int64_t first, std::int64_t count, const Tone&) const;

private:
    LowCut bass_;
    std::optional<LowCut> middle_, treble_; // not if the file has nothing up there
};

} // namespace librestory
