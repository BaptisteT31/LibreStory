// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <vector>

namespace librestory {

// Tells when music has to be low, because something else is heard. It goes down over
// half a second before a word and comes back after the last one. Pauses of up to 1.4 s
// do not bring it back. The result depends on the place in the sequence alone.
class Ducker {
public:
    explicit Ducker(int rate) : grid_(rate / 100) {}
    // Samples that are needed before the first and after the last one.
    std::int64_t before() const { return (smooth + after_ + wide + 1) * grid_; }
    std::int64_t after() const { return (1 + smooth + before_ + wide + 1) * grid_; }
    // From 0, as it is, to 1, low, for each sample. `others` is the stereo sound of
    // everything else, from before() samples ahead of the first one to after() behind the last.
    std::vector<double> shares(std::int64_t first, std::int64_t count, const std::vector<float>& others) const;

private:
    // Hundredths of a second. How long it stays low before and after a sound, how long half
    // a change takes, and what a level is measured on at each side.
    static constexpr std::int64_t before_ = 50, after_ = 90, smooth = 25, wide = 2;
    std::int64_t grid_;
};

} // namespace librestory
