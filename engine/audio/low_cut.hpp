// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace librestory {

// Removes what lies below a frequency, such as rumble and knocks on a desk. A tone at
// that frequency loses half of its level, one at half of it everything that can be
// heard, and one at twice as much nothing. It does not shift the sound in time, and a
// sample depends only on what is around it in the file.
class LowCut {
public:
    LowCut(int rate, int hz);
    // Samples that are needed before the first and after the last one.
    std::int64_t reach() const { return half_ + 3 * grid_; }
    // Stereo. The input begins at the sample `first` - reach().
    std::vector<float> apply(const float* input, std::int64_t first, std::int64_t count) const;

private:
    std::int64_t grid_, half_;
    std::vector<double> low_; // weights of the part that is taken away, from the middle
    std::vector<std::array<double, 6>> between_;
};

} // namespace librestory
