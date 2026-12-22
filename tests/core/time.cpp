// SPDX-License-Identifier: GPL-3.0-only
#include "core/time/time.hpp"

#include <limits>
#include <stdexcept>

#include "tests/check.hpp"

using namespace librestory;

constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
constexpr auto minimum = std::numeric_limits<std::int64_t>::min();

int main() {
    // T01: adjacent frames partition the audio at every rate, over 10,000 cuts.
    for (const Rational rate : {Rational{24}, Rational{25}, Rational{30}, Rational{60}, Rational{24000, 1001},
                                Rational{30000, 1001}, Rational{60000, 1001}})
        for (const std::int32_t hz : {44100, 48000, 96000}) {
            std::int64_t previous = 0;
            for (std::int64_t frame = 0; frame <= 10000; ++frame) {
                const auto sample = sampleBoundary(frame, rate, hz);
                CHECK(sample);
                const Rational error = Rational{*sample} - Rational{frame} * Rational{hz} / rate;
                CHECK(error <= Rational(1, 2) && error > Rational(-1, 2));
                CHECK(frame == 0 ? *sample == 0 : *sample > previous);
                previous = *sample;
            }
        }
    CHECK(*sampleBoundary(10000, {30000, 1001}, 48000) == 16016000);
    CHECK(*sampleBoundary(1, {2}, 1) == 1); // ties go up
    CHECK(sampleBoundary(-1, {25}, 48000).error() == Error::InvalidArgument);
    CHECK(sampleBoundary(1, {0}, 48000).error() == Error::InvalidArgument);
    CHECK(sampleBoundary(1, {25}, 0).error() == Error::InvalidArgument);
    CHECK(sampleBoundary(maximum, {1, maximum}, 96000).error() == Error::Overflow);
    CHECK(sampleBoundary(maximum, {25}, 48000).error() == Error::Overflow);

    // T02: variable durations and a negative origin.
    const auto times = FrameTimes::make({-15, 20, 45, 99}, 120);
    CHECK(times);
    CHECK(!times->at(-16) && !times->at(120));
    CHECK(times->at(-15) == 0u && times->at(19) == 0u && times->at(20) == 1u);
    CHECK(times->at(98) == 2u && times->at(119) == 3u);
    CHECK(!FrameTimes::make({}, 1) && !FrameTimes::make({0, 0}, 1) && !FrameTimes::make({0, 5}, 5));

    CHECK(Rational(6, -4) == Rational(-3, 2));
    CHECK(Rational(minimum, minimum) == Rational(1));
    CHECK(Rational(1, 3) + Rational(1, 6) == Rational(1, 2));
    CHECK(Rational(1, 3) < Rational(maximum / 2, maximum) && Rational(-1, 2) < Rational(-1, 3));
    CHECK(floor(Rational(-1, 3)) == -1 && floor(Rational(-3)) == -3 && floor(Rational(7, 2)) == 3);
    CHECK_THROWS(Rational(1, 0), std::invalid_argument);
    CHECK_THROWS(Rational(1) / Rational(0), std::invalid_argument);
    CHECK_THROWS(Rational(1, minimum), std::overflow_error);
    CHECK_THROWS(Rational(maximum) + Rational(1), std::overflow_error);
    CHECK_THROWS(Rational(1, maximum) * Rational(1, 2), std::overflow_error);
    CHECK_THROWS(checkedAdd(maximum, 1), std::overflow_error);
    CHECK_THROWS(checkedSub(minimum, 1), std::overflow_error);
}
