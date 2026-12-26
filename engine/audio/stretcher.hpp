// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "core/time/time.hpp"

namespace librestory {

// Plays a file faster or slower without changing its pitch. Overlapping pieces of 40 ms
// are taken from the file at the wanted speed. Each is moved by up to 10 ms to where it
// continues the one before it best (WSOLA), so nothing drifts.
//
// Such a chain depends on where it began. It begins again in every block, at its quietest
// place, and the pieces before that approach it in small steps, so that the seam is hard
// to hear. So a block depends on its place in the file alone.
class Stretcher {
public:
    Stretcher(int rate, const Rational& speed) : hop_(rate / 50), search_(rate / 100), speed_(speed) {}
    // A speed that changes evenly. At second t of the result, which is never on the other
    // side of zero, the file is at `still` + `gain` * t * t / 2. So zero is where it would
    // stand still, and the result does not depend on where a clip was cut.
    struct Ramp {
        double still = 0, gain = 0;
        friend bool operator==(const Ramp&, const Ramp&) = default;
    };
    Stretcher(int rate, const Ramp& ramp) : hop_(rate / 50), search_(rate / 100), ramp_(ramp), rate_(rate) {}
    // Samples of a block of the result. Sample n of the result plays about n * speed of the file.
    std::int64_t length() const { return each * hop_; }
    // Samples of the file that a block needs.
    std::pair<std::int64_t, std::int64_t> needs(std::int64_t block) const;
    // A stereo block from exactly those samples.
    std::vector<float> block(std::int64_t block, const std::vector<float>& file) const;

private:
    static constexpr std::int64_t each = 50; // pieces, so a block lasts a second
    static constexpr std::int64_t approach = 8; // pieces before a new chain
    std::int64_t centre(std::int64_t piece) const; // before it is moved
    std::int64_t hop_, search_;
    Rational speed_{1};
    std::optional<Ramp> ramp_;
    int rate_ = 0;
};

} // namespace librestory
