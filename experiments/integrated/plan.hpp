// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <algorithm>
#include <array>
#include <cmath>

constexpr int64_t boundary(int64_t frame, int rate=30, int base=1) {
    return (frame*48000*base + rate/2)/rate;
}
constexpr int length = 360;
struct Plan {
    int roll = 0;
    bool pip = true, grade = true;
    // A linked roll changes the first cut on both video and audio.
    int cut(int j) const { return j*60 + (j == 1 ? roll : 0); }
    int scene(int n) const { return n < cut(1) ? 0 : std::max(1,n/60); }
    int source(int n) const { return (n%180)+15; }
    double weight(int n) const {
        int j = scene(n);
        double fade = j==5 ? 0 : std::max(0.,(n-cut(j+1)+13)/13.);
        return j%2 ? 1.-fade : fade;
    }
    int16_t mix(int i) const {
        constexpr int interval = boundary(1);
        int n = i/interval;
        double t = (boundary(source(n)) + i%interval)/48000.;
        double w = weight(n);
        double pulse = std::exp(-8.*(t*2-std::floor(t*2)));
        return int16_t(2000*pulse*((1-w)*std::sin(1382.30*t)+w*std::sin(2073.45*t))
                       + 440*std::sin(691.15*t));
    }
};
