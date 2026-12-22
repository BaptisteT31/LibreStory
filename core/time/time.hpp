// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <compare>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/result.hpp"

namespace librestory {

// Exact time in lowest terms with a positive denominator.
// Construction throws std::invalid_argument for a zero denominator. Any result
// that does not fit in 64 bits throws std::overflow_error. Public entry points
// of the core turn both into an Error.
class Rational {
public:
    constexpr Rational() = default;
    Rational(std::int64_t numerator, std::int64_t denominator = 1);
    std::int64_t num() const { return num_; }
    std::int64_t den() const { return den_; }

    friend Rational operator+(const Rational&, const Rational&);
    friend Rational operator-(const Rational&, const Rational&);
    friend Rational operator*(const Rational&, const Rational&);
    friend Rational operator/(const Rational&, const Rational&);
    friend bool operator==(const Rational&, const Rational&) = default;
    friend std::strong_ordering operator<=>(const Rational&, const Rational&);

private:
    std::int64_t num_ = 0;
    std::int64_t den_ = 1;
};

// Largest integer that is not above the value.
std::int64_t floor(const Rational&);

std::int64_t checkedAdd(std::int64_t, std::int64_t);
std::int64_t checkedSub(std::int64_t, std::int64_t);

// Half-open interval [start, end) in sequence frames.
struct Range {
    std::int64_t start = 0;
    std::int64_t end = 0;
    bool empty() const { return end <= start; }
    bool contains(std::int64_t frame) const { return frame >= start && frame < end; }
    friend bool operator==(const Range&, const Range&) = default;
};

// First audio sample of a frame: nearest sample, ties upward. Boundaries are
// always derived from the absolute frame, so rounding never accumulates.
Result<std::int64_t> sampleBoundary(std::int64_t frame, const Rational& rate, std::int32_t hz);

// Presentation times of one stream, in ticks of its own time base. The origin
// may be negative and durations may vary.
class FrameTimes {
public:
    static Result<FrameTimes> make(std::vector<std::int64_t> pts, std::int64_t end);
    // Index of the picture shown at a tick, or nothing outside the stream.
    std::optional<std::size_t> at(std::int64_t tick) const;

private:
    FrameTimes(std::vector<std::int64_t> pts, std::int64_t end);
    std::vector<std::int64_t> pts_;
    std::int64_t end_;
};

} // namespace librestory
