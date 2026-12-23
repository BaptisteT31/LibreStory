// SPDX-License-Identifier: GPL-3.0-only
// Writes files and reads every picture and sample back.
#include "engine/media/writer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

#include "tests/check.hpp"

using namespace librestory;
namespace fs = std::filesystem;

namespace {

// Flat areas, so that compression leaves the colors alone. The first row of
// blocks holds the number of the picture.
Image drawing(int number, int width, int height) {
    constexpr std::uint32_t colors[] = {0xffc02020, 0xff20c020, 0xff2020c0, 0xffc0c0c0, 0xff808080, 0xff101010, 0xffffffff, 0xffc0c020};
    Image image{width, height, {}};
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const int column = x * 8 / width;
            const bool bit = number >> column & 1;
            image.pixels.push_back(y < height / 2 ? (bit ? 0xffffffffu : 0xff000000u) : colors[column]);
        }
    return image;
}

double tone(std::int64_t sample, int channel, int rate) {
    // A change of pitch each half second, so that a shift cannot hide.
    const double pitch = 300 + 170 * static_cast<double>(sample / (rate / 2)) + 50 * channel;
    return 0.4 * std::sin(2 * std::numbers::pi * pitch * static_cast<double>(sample) / rate);
}

void roundTrip(const fs::path& file, const WriterSettings& settings, int count) {
    auto created = MediaWriter::create(file, settings);
    CHECK(created);
    auto writer = std::move(created).value();
    const auto boundary = [&](std::int64_t frame) { return *sampleBoundary(frame, settings.frameRate, settings.sampleRate); };
    for (int i = 0; i < count; ++i) {
        CHECK(!writer.picture(drawing(i, settings.width, settings.height)));
        std::vector<float> sound;
        for (auto s = boundary(i); s < boundary(i + 1); ++s)
            for (const int channel : {0, 1}) sound.push_back(static_cast<float>(tone(s, channel, settings.sampleRate)));
        CHECK(!writer.sound(sound));
    }
    CHECK(!writer.finish());

    const auto info = probe(file);
    CHECK(info && info->streams.size() == 2);
    const auto& stream = info->streams[0];
    CHECK(stream.width == settings.width && stream.height == settings.height && stream.frameRate == settings.frameRate);
    CHECK(stream.codec == (settings.lossless ? "ffv1" : "h264") && info->streams[1].codec == (settings.lossless ? "flac" : "aac"));
    CHECK(settings.lossless || (stream.matrix == "bt709" && stream.primaries == "bt709" && stream.range == "tv"));
    auto reader = std::move(VideoReader::open(file, 0)).value();
    CHECK(reader.size() == static_cast<std::size_t>(count));
    int worst = 0;
    for (int i = 0; i < count; ++i) {
        // Containers round times, so the middle of a frame decides.
        CHECK(reader.indexAt(Rational{2 * i + 1, 2} / settings.frameRate) == static_cast<std::size_t>(i));
        const auto image = toImage(*reader.read(static_cast<std::size_t>(i)), reader.info(), settings.width, settings.height);
        const Image wanted = drawing(i, settings.width, settings.height);
        CHECK(image && image->width == wanted.width && image->height == wanted.height);
        if (settings.lossless) {
            CHECK(image->pixels == wanted.pixels);
            continue;
        }
        for (int block = 0; block < 16; ++block) {
            const auto at = static_cast<std::size_t>((block / 8 * 2 + 1) * settings.height / 4 * settings.width +
                                                     (block % 8 * 2 + 1) * settings.width / 16);
            for (int shift = 0; shift < 24; shift += 8)
                worst = std::max(worst, std::abs(static_cast<int>(image->pixels[at] >> shift & 255) - static_cast<int>(wanted.pixels[at] >> shift & 255)));
        }
    }
    auto sound = std::move(AudioReader::open(file, 1)).value();
    CHECK(sound.rate() == settings.sampleRate && sound.channels() == 2 && sound.start() == 0 && sound.end() == boundary(count));
    const auto block = sound.read(0, static_cast<int>(boundary(count)));
    CHECK(block && !block->damaged);
    double error = 0;
    for (std::int64_t i = 0; i < boundary(count) * 2; ++i)
        error = std::max(error, std::abs(static_cast<double>(block->samples[static_cast<std::size_t>(i)]) - tone(i / 2, static_cast<int>(i % 2), settings.sampleRate)));
    std::printf("%s: GPU %d, color error %d of 255, sound error %.6f\n", file.filename().string().c_str(), writer.hardware(), worst, error);
    CHECK(worst <= 6 && error <= (settings.lossless ? 1e-6 : 0.1));
}

} // namespace

int main() {
    const auto folder = fs::current_path() / "writer-fixtures";
    fs::remove_all(folder);
    fs::create_directories(folder);
    const Rational film(24000, 1001);
    roundTrip(folder / fs::path(u8"été.mkv"), {320, 176, film, 48000, true, true}, 70);
    roundTrip(folder / "whole.mkv", {642, 362, Rational{25}, 44100, true, true}, 60);
    roundTrip(folder / "cpu.mp4", {640, 360, film, 48000, false, false}, 130);
    roundTrip(folder / "gpu.mp4", {1280, 720, Rational(60000, 1001), 48000, false, true}, 130);
    roundTrip(folder / "whole.mp4", {640, 360, Rational{25}, 44100, false, false}, 60);
    roundTrip(folder / "one.mp4", {640, 360, Rational{30}, 48000, false, true}, 1);

    { // Colors lie where players look for them: on the left pixel of each pair.
        auto writer = std::move(MediaWriter::create(folder / "place.mp4", {640, 360, Rational{30}, 48000, false, false, 40'000'000})).value();
        Image ramp{640, 360, Pixels(640 * 360)};
        const auto red = [](int x) { return 60 + (x % 32 < 16 ? x % 32 : 31 - x % 32) * 8; };
        for (std::size_t at = 0; at < ramp.pixels.size(); ++at) ramp.pixels[at] = 0xff003c3cu | static_cast<std::uint32_t>(red(static_cast<int>(at % 640))) << 16;
        for (int i = 0; i < 10; ++i) CHECK(!writer.picture(ramp) && !writer.sound(std::vector<float>(3200)));
        CHECK(!writer.finish());
        auto reader = std::move(VideoReader::open(folder / "place.mp4", 0)).value();
        const auto picture = reader.read(5);
        CHECK(picture && (picture->format == "yuv420p" || picture->format == "nv12"));
        const bool packed = picture->format == "nv12";
        double rising = 0, falling = 0;
        for (int y = 40; y < 140; ++y)
            for (int x = 16; x < 304; ++x) {
                const int part = 2 * x % 32;
                if (part % 16 < 4 || part % 16 > 12) continue;
                const double wanted = 128 + .5 * (red(2 * x) - 60) * 224 / 255;
                (part < 16 ? rising : falling) += picture->planes[packed ? 1 : 2][y * picture->strides[packed ? 1 : 2] + (packed ? 2 * x + 1 : x)] - std::round(wanted);
            }
        const double shift = (rising - falling) / (2. * 100 * 18 * 5); // half a pixel is 1.75
        std::printf("colors of an export: %.2f levels off to one side\n", shift);
        CHECK(std::abs(shift) < .5);
    }

    { // The bit rate is respected on moving detail. Pure noise does not compress enough for a low one.
        const auto size = [&](bool hardware, std::int64_t rate) {
            auto writer = std::move(MediaWriter::create(folder / "rate.mp4", {640, 360, Rational{30}, 48000, false, hardware, rate})).value();
            std::uint32_t state = 1;
            for (int i = 0; i < 180; ++i) {
                Image detail{640, 360, Pixels(640 * 360)};
                for (int at = 0; at < 640 * 360; ++at) {
                    const int x = at % 640, y = at / 640;
                    state = state * 1664525u + 1013904223u;
                    const double gray = 120 + 40 * std::sin((x + i) * .02) + 40 * std::sin((x + 3 * i) * .9 + y * .4) + 30 * std::sin(y * .7 - i * .5) + (state >> 28);
                    detail.pixels[static_cast<std::size_t>(at)] = 0xff000000u | static_cast<std::uint32_t>(std::clamp(gray, 0., 255.)) * 0x010101u;
                }
                CHECK(!writer.picture(detail) && !writer.sound(std::vector<float>(3200)));
            }
            CHECK(!writer.finish());
            return static_cast<double>(fs::file_size(folder / "rate.mp4")) * 8 / 6;
        };
        for (const bool hardware : {false, true}) {
            const double low = size(hardware, 1'000'000), high = size(hardware, 8'000'000);
            std::printf("GPU %d: %.1f and %.1f Mbit/s for 1 and 8\n", hardware, low / 1e6, high / 1e6);
            CHECK(std::abs(low / 1e6 - 1) < .25 && std::abs(high / 8e6 - 1) < .25);
        }
        CHECK(goodBitRate(1920, 1080, Rational{30}) == 16'000'000 && goodBitRate(3840, 2160, Rational{30}) < 4 * 16'000'000);
    }

    const WriterSettings good{320, 176, Rational{30}, 48000, true, true};
    for (WriterSettings bad : {WriterSettings{321, 176, Rational{30}, 48000, true, true}, {0, 176, Rational{30}, 48000, true, true},
                               {320, 176, Rational{0}, 48000, true, true}, {320, 176, Rational{30}, 0, true, true}})
        CHECK(!MediaWriter::create(folder / "bad.mkv", bad));
    CHECK(!fs::exists(folder / "bad.mkv"));
    const auto nowhere = MediaWriter::create(folder / "none" / "a.mkv", good);
    CHECK(!nowhere && nowhere.error() == Error::WriteFailed);
    {
        auto writer = std::move(MediaWriter::create(folder / "left.mkv", good)).value();
        CHECK(writer.picture(drawing(0, 100, 100)) == Error::InvalidArgument);
        CHECK(writer.sound(std::vector<float>(3)) == Error::InvalidArgument);
    }
    CHECK(fs::remove(folder / "left.mkv")); // released without finish()
    fs::remove_all(folder);
}
