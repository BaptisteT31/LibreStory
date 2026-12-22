// SPDX-License-Identifier: GPL-3.0-only
#include "core/time/time.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace librestory {
namespace {

__extension__ typedef __int128 Wide;

std::int64_t narrow(Wide value) {
    if (value < std::numeric_limits<std::int64_t>::min() ||
        value > std::numeric_limits<std::int64_t>::max())
        throw std::overflow_error("Time value exceeds 64 bits");
    return static_cast<std::int64_t>(value);
}

Wide add(Wide a, Wide b) {
    Wide sum;
    if (__builtin_add_overflow(a, b, &sum)) throw std::overflow_error("Time sum");
    return sum;
}

Wide multiply(Wide a, Wide b) {
    Wide product;
    if (__builtin_mul_overflow(a, b, &product)) throw std::overflow_error("Time product");
    return product;
}

std::pair<Wide, Wide> reduce(Wide num, Wide den) {
    if (den == 0) throw std::invalid_argument("Zero denominator");
    // Products of two 64-bit values never reach the minimum of a Wide.
    if (den < 0) {
        num = -num;
        den = -den;
    }
    Wide a = num < 0 ? -num : num;
    Wide b = den;
    while (b) a = std::exchange(b, a % b);
    return {num / a, den / a};
}

Rational make(Wide num, Wide den) {
    auto [n, d] = reduce(num, den);
    return {narrow(n), narrow(d)};
}

} // namespace

Rational::Rational(std::int64_t numerator, std::int64_t denominator) {
    auto [n, d] = reduce(numerator, denominator);
    num_ = narrow(n);
    den_ = narrow(d);
}

Rational operator+(const Rational& a, const Rational& b) {
    return make(add(multiply(a.num_, b.den_), multiply(b.num_, a.den_)), multiply(a.den_, b.den_));
}

Rational operator-(const Rational& a, const Rational& b) {
    return make(add(multiply(a.num_, b.den_), -multiply(b.num_, a.den_)), multiply(a.den_, b.den_));
}

Rational operator*(const Rational& a, const Rational& b) {
    return make(multiply(a.num_, b.num_), multiply(a.den_, b.den_));
}

Rational operator/(const Rational& a, const Rational& b) {
    return make(multiply(a.num_, b.den_), multiply(a.den_, b.num_));
}

std::strong_ordering operator<=>(const Rational& a, const Rational& b) {
    const Wide left = multiply(a.num_, b.den_);
    const Wide right = multiply(b.num_, a.den_);
    if (left < right) return std::strong_ordering::less;
    if (left > right) return std::strong_ordering::greater;
    return std::strong_ordering::equal;
}

std::int64_t floor(const Rational& value) {
    const std::int64_t whole = value.num() / value.den();
    return value.num() % value.den() < 0 ? whole - 1 : whole;
}

std::int64_t checkedAdd(std::int64_t a, std::int64_t b) { return narrow(Wide(a) + b); }
std::int64_t checkedSub(std::int64_t a, std::int64_t b) { return narrow(Wide(a) - b); }

Result<std::int64_t> sampleBoundary(std::int64_t frame, const Rational& rate, std::int32_t hz) {
    if (frame < 0 || rate.num() <= 0 || hz <= 0) return Error::InvalidArgument;
    try {
        const Wide scaled = multiply(multiply(frame, hz), rate.den());
        return narrow(add(multiply(scaled, 2), rate.num()) / multiply(rate.num(), 2));
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
}

FrameTimes::FrameTimes(std::vector<std::int64_t> pts, std::int64_t end)
    : pts_(std::move(pts)), end_(end) {}

Result<FrameTimes> FrameTimes::make(std::vector<std::int64_t> pts, std::int64_t end) {
    if (pts.empty() || end <= pts.back() ||
        std::adjacent_find(pts.begin(), pts.end(), std::greater_equal<>{}) != pts.end())
        return Error::InvalidArgument;
    return FrameTimes(std::move(pts), end);
}

std::optional<std::size_t> FrameTimes::at(std::int64_t tick) const {
    if (tick < pts_.front() || tick >= end_) return std::nullopt;
    const auto next = std::upper_bound(pts_.begin(), pts_.end(), tick);
    return static_cast<std::size_t>(next - pts_.begin()) - 1;
}

} // namespace librestory
