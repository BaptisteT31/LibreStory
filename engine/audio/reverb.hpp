// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/edit/model.hpp"

namespace librestory {

// What comes back from the walls after a sound: many quiet repeats in a random order for
// a room or a hall, and five clear ones for an echo. Late repeats are duller. At full
// amount a room or a hall gives back as much power as the sound has.
// A sample depends only on its position and on what was heard before it.
class Reverb {
public:
    Reverb(int rate, Room);
    // Samples that are needed before the first one. The same for every room.
    static std::int64_t reach(int rate) { return rate * 3LL / 2 + rate / 1000 + 8; }
    // What comes back, without the sound itself. Stereo. The input begins at the
    // sample `first` - reach(), and the result at `first`.
    std::vector<float> apply(const float* input, std::int64_t count) const;

private:
    struct Repeat {
        std::int64_t after; // samples
        float loud;
    };
    struct Part { // repeats that are equally dull
        std::int64_t width; // samples of the average that makes them so
        std::array<std::vector<Repeat>, 2> sides;
    };
    std::int64_t reach_;
    std::array<Part, 4> parts_;
};

} // namespace librestory
