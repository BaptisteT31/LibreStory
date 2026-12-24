// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <map>
#include <vector>

namespace librestory {

// Lowers a noise that is always there, such as a fan or hiss, by up to a number of
// decibels. For each frequency, the noise is the quietest moment of about 1.7 s on each
// side. What is well above it stays. Meant for voices, because a tone that is held for
// seconds counts as noise. It does not shift the sound in time, both channels change
// alike, and a sample depends only on what is around it in the file.
class Denoiser {
public:
    explicit Denoiser(int rate);
    // Samples that are needed before the first and after the last one.
    std::int64_t reach() const { return (static_cast<std::int64_t>(wide + 2) * block + slow + 2) * hop_ + size_; }
    // The quietest powers of a third of a second by frequency. They depend on their place
    // in the file only, so the next request can use them again.
    static constexpr std::int64_t block = 32; // steps
    using Floors = std::map<std::int64_t, std::vector<float>>;
    // Stereo. The input begins at the sample `first` - reach(). Adds the
    // missing floors.
    std::vector<float> apply(const float* input, std::int64_t first, std::int64_t count, double decibels, Floors&) const;

private:
    static constexpr std::int64_t wide = 4, slow = 4, quick = 2; // blocks, and steps, on each side
    // Left in the real and right in the imaginary part, so one transform does both.
    struct Spectrum { std::vector<double> re, im; };
    void transform(Spectrum&, bool back) const;
    Spectrum step(const float* input, std::int64_t inputFirst, std::int64_t index) const;
    // Of both channels, averaged with the nearest frequencies.
    std::vector<double> powers(const Spectrum&) const;

    std::int64_t size_, hop_;
    std::vector<double> window_;
    std::vector<double> cos_, sin_; // for halves of 1, 2, 4 and so on, one after the other
};

} // namespace librestory
