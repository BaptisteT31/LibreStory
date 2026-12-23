// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Writes a small video whose pictures carry their own number, so that a test can
// identify a decoded picture without trusting any decoder state.
struct Fixture {
    std::string codec = "mpeg4";
    int bFrames = 2;
    int gop = 48;
    int timeBase = 30000;
    int rotation = 0; // clockwise
    int blue = 128;    // chroma of the whole picture
    int red = 128;
    int matrix = 2;    // AVColorSpace, 2 is undeclared
    bool fullRange = false;
    int place = 0;     // AVChromaLocation, 0 is undeclared
    int ramp = 0;      // added to blue for each color sample to the right and to red for each one down, 24 times and again
    int pixelWidth = 1; // of an aspect pixelWidth:1
    int silent = -1; // I or B picture whose packet decodes to nothing, MPEG-4 only
    std::vector<std::int64_t> times; // presentation times in ticks
};

inline constexpr int fixtureWidth = 320;
inline constexpr int fixtureHeight = 176;

void write(const std::filesystem::path&, const Fixture&);
// Two channels at 48 kHz, interleaved. Time jumps ahead by `gap` samples at the
// sample `gapAt`, which must be a multiple of 1024.
struct AudioFixture {
    std::string codec = "pcm_s16le";
    std::vector<float> samples;
    std::int64_t gapAt = 0;
    std::int64_t gap = 0;
};

void write(const std::filesystem::path&, const AudioFixture&);
// Copies the first stream of both files into a new one.
void mux(const std::filesystem::path& out, const std::filesystem::path& first, const std::filesystem::path& second);
// The number drawn as sixteen gray blocks in the first plane, or -1.
int number(const std::uint8_t* plane, int stride, int bytesPerSample = 1, int maximum = 255);
