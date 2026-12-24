// SPDX-License-Identifier: GPL-3.0-only
// Without arguments: self-generated files. With "FILE REFERENCE START LENGTH LEAD
// TOLERANCE": compares one file with samples that another decoder wrote as 32-bit
// floats. LEAD is the number of priming samples it left in, see codecs.py.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>

#include "engine/media/media.hpp"
#include "tests/check.hpp"
#include "tests/media/fixture.hpp"
#include "tests/media/interrupting.hpp"

using namespace librestory;
namespace fs = std::filesystem;

namespace {

int audioStream(const fs::path& path) {
    const auto info = probe(path);
    CHECK(info);
    for (const auto& stream : info->streams)
        if (stream.kind == StreamKind::Audio) return stream.index;
    CHECK(!"No audio stream");
    return -1;
}

AudioReader openAudio(const fs::path& path) {
    auto opened = AudioReader::open(path, audioStream(path));
    if (!opened) std::fprintf(stderr, "%s: %s\n", path.string().c_str(), name(opened.error()).data());
    CHECK(opened);
    return std::move(opened).value();
}

// Compares sequential, backward and random requests with the expected samples.
void matches(const fs::path& path, const std::vector<float>& expected, float tolerance, std::int64_t start = 0) {
    AudioReader reader = openAudio(path);
    const auto channels = static_cast<std::size_t>(reader.channels());
    const auto length = static_cast<std::int64_t>(expected.size() / channels);
    if (reader.start() != start || reader.end() != start + length)
        std::fprintf(stderr, "%s: [%lld, %lld) instead of [%lld, %lld)\n", path.string().c_str(),
                     static_cast<long long>(reader.start()), static_cast<long long>(reader.end()),
                     static_cast<long long>(start), static_cast<long long>(start + length));
    CHECK(reader.start() == start && reader.end() == start + length);
    const auto expect = [&](std::int64_t first, std::int64_t count) {
        const auto block = reader.read(start + first, static_cast<int>(count));
        CHECK(block && !block->damaged && block->samples.size() == static_cast<std::size_t>(count) * channels);
        for (std::size_t i = 0; i < block->samples.size(); ++i) {
            const float want = expected[static_cast<std::size_t>(first) * channels + i];
            if (std::abs(block->samples[i] - want) > tolerance) {
                std::fprintf(stderr, "%s: request %lld+%lld, value %zu: %f instead of %f\n", path.string().c_str(),
                             static_cast<long long>(first), static_cast<long long>(count), i,
                             static_cast<double>(block->samples[i]), static_cast<double>(want));
                std::exit(1);
            }
        }
    };
    for (std::int64_t at = 0; at < length; at += 800) expect(at, std::min<std::int64_t>(800, length - at));
    for (std::int64_t at = (length - 1) / 4801 * 4801; at >= 0; at -= 4801) expect(at, std::min<std::int64_t>(4801, length - at));
    std::mt19937 random(3);
    for (int i = 0; i < 200; ++i) {
        const auto first = static_cast<std::int64_t>(random() % static_cast<std::uint64_t>(length));
        expect(first, std::min<std::int64_t>(1 + random() % 6000, length - first));
    }
    CHECK(reader.read(start - 1, 2).error() == Error::OutsideSource);
    CHECK(reader.read(start + length - 1, 2).error() == Error::OutsideSource);
    CHECK(reader.read(start, 0).error() == Error::InvalidArgument);
}

// Unrelated neighbors, so an offset of one sample cannot pass.
std::vector<float> noise(std::size_t samples) {
    std::mt19937 random(9);
    std::vector<float> values(samples * 2);
    for (auto& value : values) value = static_cast<float>(static_cast<int>(random() % 60000) - 30000) / 32768.0f;
    return values;
}

// Smooth sound that a lossy codec keeps, with a frequency that never repeats.
std::vector<float> sweep(std::size_t samples) {
    std::vector<float> values;
    for (std::size_t i = 0; i < samples; ++i) {
        const double t = static_cast<double>(i) / 48000;
        for (const double base : {200.0, 330.0}) values.push_back(static_cast<float>(0.4 * std::sin(6.283185307 * t * (base + 60 * t))));
    }
    return values;
}

void lossy(const fs::path& path, const std::vector<float>& original) {
    AudioReader reader = openAudio(path);
    CHECK(reader.start() == 0 && reader.end() >= static_cast<std::int64_t>(original.size() / 2));
    const auto difference = [&](int offset) {
        const auto block = reader.read(48000 + offset, 4800);
        CHECK(block);
        double sum = 0;
        for (std::size_t i = 0; i < block->samples.size(); ++i) sum += std::pow(block->samples[i] - original[96000 + i], 2);
        return std::sqrt(sum / static_cast<double>(block->samples.size()));
    };
    CHECK(difference(0) < 0.01);
    for (const int offset : {-1024, -2, -1, 1, 2, 1024}) CHECK(difference(offset) > difference(0));
}

void gapsAreSilent(const fs::path& folder) {
    AudioFixture fixture;
    fixture.codec = "pcm_s16le";
    fixture.samples = noise(48000);
    fixture.gapAt = 24000 / 1024 * 1024;
    fixture.gap = 12345;
    write(folder / "gap.mkv", fixture);
    // Matroska stores milliseconds, so the sound after the gap can move by half of one.
    AudioReader reader = openAudio(folder / "gap.mkv");
    CHECK(std::abs(reader.end() - (48000 + fixture.gap)) <= 24);
    const auto shift = static_cast<std::size_t>(reader.end() - 48000);
    const auto cut = static_cast<std::size_t>(fixture.gapAt) * 2;
    std::vector<float> expected(fixture.samples.begin(), fixture.samples.begin() + static_cast<std::ptrdiff_t>(cut));
    expected.resize(cut + shift * 2);
    expected.insert(expected.end(), fixture.samples.begin() + static_cast<std::ptrdiff_t>(cut), fixture.samples.end());
    matches(folder / "gap.mkv", expected, 0);
}

void cancels(const fs::path& path, const std::vector<float>& expected) {
    std::stop_source stopped;
    stopped.request_stop();
    CHECK(AudioReader::open(path, 0, stopped.get_token()).error() == Error::Cancelled);
    AudioReader reader = openAudio(path);
    int cancelled = 0;
    for (int i = 0; i < 60; ++i) {
        std::stop_source stop;
        std::jthread canceller([&] {
            std::this_thread::sleep_for(std::chrono::microseconds(i * 10));
            stop.request_stop();
        });
        const auto block = reader.read(i * 1543 % 52000, 48000, stop.get_token());
        if (!block) {
            CHECK(block.error() == Error::Cancelled);
            ++cancelled;
        }
        const auto after = reader.read(i * 1777 % 99000, 10);
        CHECK(after && after->samples[5] == expected[static_cast<std::size_t>(i * 1777 % 99000) * 2 + 5]);
    }
    CHECK(cancelled > 0);
}

void interruptedReadsLeaveNothing(const fs::path& path, const std::vector<float>& expected) {
    const auto bytes = std::make_shared<Interrupting>(path);
    auto reader = std::move(AudioReader::open(MediaFile(path, bytes), 0)).value();
    const auto right = [&](std::int64_t from) {
        const auto block = reader.read(from, 1000);
        return block && !block->damaged && std::equal(block->samples.begin(), block->samples.end(), expected.begin() + from * 2);
    };
    int cancelled = 0;
    for (const std::int64_t during : {0, 40000, 90000})
        for (int at = 1; at < 10; ++at)
            for (const std::int64_t next : {0, 20000, 50000, 99000}) {
                CHECK(right(during ? 0 : 99000)); // so that it has to jump
                bytes->stop = {};
                bytes->left = at;
                const auto block = reader.read(during, 10000, bytes->stop.get_token());
                cancelled += !block;
                CHECK(block ? !block->damaged : block.error() == Error::Cancelled);
                bytes->left = 0;
                CHECK(right(next));
            }
    CHECK(cancelled > 0);
}

void damagedFiles(const fs::path& folder, const fs::path& good) {
    std::ifstream in(good, std::ios::binary);
    const std::string original{std::istreambuf_iterator<char>(in), {}};
    std::mt19937 random(17);
    int opened = 0, failed = 0, marked = 0;
    for (int round = 0; round < 100; ++round) {
        std::string data = original;
        if (round % 3 == 0) data.resize(random() % data.size());
        else
            for (int i = 0; i < (round % 3 == 1 ? 4 : 400); ++i) data[random() % data.size()] = static_cast<char>(random());
        const auto path = folder / ("damaged" + good.extension().string());
        std::ofstream(path, std::ios::binary | std::ios::trunc) << data;
        const auto began = std::chrono::steady_clock::now();
        auto result = AudioReader::open(path, 0);
        if (result) {
            ++opened;
            AudioReader reader = std::move(result).value();
            for (int i = 0; i < 8; ++i) {
                const auto length = reader.end() - reader.start();
                const auto first = static_cast<std::int64_t>(random() % static_cast<std::uint64_t>(length));
                const auto block = reader.read(reader.start() + first, static_cast<int>(std::min<std::int64_t>(4800, length - first)));
                if (!block) ++failed;
                else if (block->damaged) ++marked;
            }
        }
        CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(45));
    }
    std::printf("%s: %d of 100 damaged files opened, %d of %d requests failed, %d marked as damaged\n",
                good.extension().string().c_str(), opened, failed, opened * 8, marked);
    CHECK(opened > 10);
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 7) {
        std::ifstream in(argv[2], std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(in), {}};
        std::vector<float> expected(bytes.size() / sizeof(float));
        std::copy_n(bytes.data(), expected.size() * sizeof(float), reinterpret_cast<char*>(expected.data()));
        const auto length = std::atoll(argv[4]), lead = std::atoll(argv[5]);
        const auto channels = openAudio(argv[1]).channels();
        CHECK(static_cast<std::int64_t>(expected.size()) >= (lead + length) * channels);
        expected.erase(expected.begin(), expected.begin() + lead * channels);
        expected.resize(static_cast<std::size_t>(length * channels));
        matches(argv[1], expected, std::strtof(argv[6], nullptr), std::atoll(argv[3]));
        return 0;
    }
    const auto folder = fs::current_path() / "audio-fixtures";
    fs::remove_all(folder);
    fs::create_directories(folder);
    AudioFixture fixture;
    fixture.samples = noise(100000);
    for (const auto& [file, codec] : {std::pair{"s16.wav", "pcm_s16le"}, {"s24.mov", "pcm_s24le"}, {"f32.wav", "pcm_f32le"},
                                      {"s16.mkv", "pcm_s16le"}, {"lossless.flac", "flac"}, {"lossless.mkv", "flac"},
                                      {"lossless.mp4", "flac"}}) {
        fixture.codec = codec;
        write(folder / file, fixture);
        matches(folder / file, fixture.samples, 0);
    }
    fixture.codec = "aac";
    fixture.samples = sweep(100000);
    for (const char* file : {"lossy.mp4", "lossy.mkv"}) {
        write(folder / file, fixture);
        lossy(folder / file, fixture.samples);
    }
    gapsAreSilent(folder);
    cancels(folder / "lossless.mkv", noise(100000));
    for (const char* file : {"s16.wav", "s16.mkv", "lossless.mkv", "lossless.mp4"}) interruptedReadsLeaveNothing(folder / file, noise(100000));
    damagedFiles(folder, folder / "lossless.mkv");
    damagedFiles(folder, folder / "lossy.mp4");
    CHECK(AudioReader::open(folder / "s16.wav", 1).error() == Error::InvalidArgument);
    CHECK(VideoReader::open(folder / "s16.wav", 0).error() == Error::InvalidArgument);
    fs::remove_all(folder);
}
