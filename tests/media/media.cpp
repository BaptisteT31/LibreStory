// SPDX-License-Identifier: GPL-3.0-only
// Without arguments: self-generated files. With arguments: checks one file that
// holds numbered pictures, "FILE COUNT FIRST [ADAPTER]", used by codecs.py.
#include "engine/media/media.hpp"
#include "engine/media/tone.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>

#include "tests/check.hpp"
#include "tests/media/fixture.hpp"
#include "tests/media/interrupting.hpp"

using namespace librestory;
namespace fs = std::filesystem;

namespace {

int numberOf(const Picture& picture) {
    const bool gpu = picture.format == "p010le"; // ten bits at the top of sixteen
    const bool deep = gpu || picture.format.find("10le") != std::string::npos;
    return number(picture.planes[0], picture.strides[0], deep ? 2 : 1, gpu ? 65535 : deep ? 1023 : 255);
}

int videoStream(const fs::path& path) {
    const auto info = probe(path);
    CHECK(info);
    for (const auto& stream : info->streams)
        if (stream.kind == StreamKind::Video) return stream.index;
    CHECK(!"No video stream");
    return -1;
}

// Every picture must be the requested one, whatever came before.
// A busy GPU can take seconds to start, and a busy processor needed 15 for one picture. These tests are about the pictures.
constexpr ReadLimits patient{.request = std::chrono::minutes{1}};

void exact(const fs::path& path, std::size_t count, int first = 0, const Decoding& decoding = {}) {
    auto opened = VideoReader::open(path, videoStream(path), {}, patient, decoding);
    CHECK(opened);
    VideoReader reader = std::move(opened).value();
    if (reader.size() != count) std::fprintf(stderr, "%s: %zu pictures\n", path.string().c_str(), reader.size());
    CHECK(reader.size() == count);
    const auto expect = [&](std::size_t index) {
        const auto picture = reader.read(index);
        if (!picture || numberOf(*picture) != static_cast<int>(index) + first) {
            std::fprintf(stderr, "%s: picture %zu: %s %d\n", path.string().c_str(), index,
                         picture ? "shows" : name(picture.error()).data(), picture ? numberOf(*picture) : 0);
            std::exit(1);
        }
        CHECK(!picture->damaged && picture->index == index);
        CHECK(reader.indexAt(picture->time) == index);
    };
    for (std::size_t i = 0; i < count; ++i) expect(i);
    CHECK(reader.decoded() <= count + 1); // sequential reading never seeks
    for (std::size_t i = count; i-- > 0;) expect(i);
    std::mt19937 random(5);
    for (int i = 0; i < 300; ++i) expect(random() % count);
    for (std::size_t i = 0; i + 37 < count; i += 37) {
        expect(i + 37);
        expect(i);
    }
    CHECK(reader.read(count).error() == Error::NoPicture);
}

std::vector<std::int64_t> regular(int count, std::int64_t step, std::int64_t origin = 0) {
    std::vector<std::int64_t> times;
    for (int i = 0; i < count; ++i) times.push_back(origin + i * step);
    return times;
}

// Tells why, instead of an exception that does not.
template <class T>
T must(Result<T> result, const char* what) {
    if (!result) {
        std::fprintf(stderr, "%s: %s\n", what, name(result.error()).data());
        std::exit(1);
    }
    return std::move(result).value();
}

// The GPU must return the same samples as the CPU, also after it fails.
void sameAsSoftware(const fs::path& path, const Decoding& decoding) {
    auto hard = must(VideoReader::open(path, videoStream(path), {}, patient, decoding), "open on the GPU");
    auto soft = must(VideoReader::open(path, videoStream(path), {}, patient), "open on the CPU");
    const auto compare = [&](std::size_t index) {
        const auto a = hard.read(index), b = soft.read(index);
        CHECK(a && b && a->width == b->width && a->height == b->height);
        const bool semiplanar = a->format == "nv12" || a->format == "p010le", deep = b->format == "yuv420p10le";
        const int bytes = deep ? 2 : 1, shift = a->format == "p010le" ? 6 : 0;
        const auto sample = [&](const Picture& p, int plane, int x, int y, int step, int offset, int down) {
            const auto* at = p.planes[static_cast<std::size_t>(plane)] + y * p.strides[static_cast<std::size_t>(plane)] + (x * step + offset) * bytes;
            return (bytes == 2 ? at[0] | at[1] << 8 : *at) >> down;
        };
        for (int plane = 0; plane < 3; ++plane) {
            const int w = plane ? a->width / 2 : a->width, h = plane ? a->height / 2 : a->height;
            const bool packed = semiplanar && plane;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    CHECK(sample(*a, packed ? 1 : plane, x, y, packed ? 2 : 1, packed ? plane - 1 : 0, shift) ==
                          sample(*b, plane, x, y, 1, 0, 0));
        }
    };
    for (const std::size_t index : {0u, 1u, 2u, 61u, 60u, 59u, 150u, 3u}) compare(index);
    CHECK(hard.accelerated());
    hard.failHardware();
    compare(100);
    CHECK(!hard.accelerated());
    for (const std::size_t index : {101u, 20u}) compare(index);
}

// What the GPU converts looks like what the CPU converts, also after it fails.
void sameColors(const fs::path& path, const Decoding& decoding) {
    auto hard = must(VideoReader::open(path, videoStream(path), {}, patient, decoding), "open on the GPU");
    auto soft = must(VideoReader::open(path, videoStream(path), {}, patient), "open on the CPU");
    // Not below 33 pixels: there the CPU is up to 17 levels away from the exact
    // result in a corner, and the GPU half a level.
    const bool hdr = soft.info().transfer == "smpte2084" || soft.info().transfer == "arib-std-b67";
    CHECK(hdr == (path.filename().string().starts_with("colors-pq") || path.filename().string().starts_with("colors-hlg")));
    ImageConverter converter;
    const auto compare = [&](std::size_t index, int width, int height) {
        const auto want = converter(must(soft.read(index), "read on the CPU"), soft.info(), width, height);
        const auto got = hard.show(index, width, height);
        if (!got) std::fprintf(stderr, "show on the GPU: %s\n", name(got.error()).data());
        CHECK(want && got && got->width == want->width && got->height == want->height);
        std::size_t far = 0;
        for (std::size_t i = 0; i < want->pixels.size(); ++i) {
            CHECK(got->pixels[i] >> 24 == 255);
            for (const int shift : {0, 8, 16}) {
                const int off = std::abs(static_cast<int>(got->pixels[i] >> shift & 255) - static_cast<int>(want->pixels[i] >> shift & 255));
                CHECK(off <= (hdr ? 8 : 5)); // the CPU rounds the weights of its filter, and HDR makes more of that
                far += off > 1;
            }
        }
        CHECK(far * 200 <= want->pixels.size() * 3);
    };
    for (const auto& [width, height] : {std::pair{4000, 4000}, {200, 200}, {4000, 4000}, {101, 99}, {33, 4000}}) {
        for (const std::size_t index : {0u, 7u}) compare(index, width, height);
        CHECK(hard.converted());
    }
    CHECK(hard.show(0, 0, 10).error() == Error::InvalidArgument && hard.show(hard.size(), 10, 10).error() == Error::NoPicture);
    hard.failHardware();
    for (const std::size_t index : {7u, 8u}) compare(index, 200, 200);
    CHECK(!hard.converted() && !hard.accelerated());
}

void timesAndRanges(const fs::path& folder) {
    // T02: unequal durations, a gap and a start away from zero.
    Fixture fixture;
    fixture.timeBase = 1000;
    std::int64_t at = 1250;
    for (int i = 0; i < 200; ++i) {
        fixture.times.push_back(at);
        at += i % 2 ? 47 : 20;
        if (i == 99) at += 1500;
    }
    const auto path = folder / fs::path(L"durées variables ✂.mkv").filename();
    write(folder / "vfr.mkv", fixture);
    fs::rename(folder / "vfr.mkv", path); // names outside ASCII must open
    auto reader = std::move(VideoReader::open(path, 0)).value();
    CHECK(reader.size() == 200 && reader.start() == Rational(1250, 1000));
    CHECK(reader.end() == Rational(fixture.times[199] + 20, 1000)); // not declared in the file
    for (std::size_t i = 0; i < 200; ++i) {
        const Rational time(fixture.times[i], 1000);
        CHECK(reader.indexAt(time) == i);
        CHECK(reader.indexAt(time + Rational(1, 3000)) == i);
        const auto before = reader.indexAt(time - Rational(1, 3000));
        CHECK(i ? before == i - 1 : !before);
    }
    CHECK(!reader.indexAt(reader.end()) && !reader.indexAt(Rational{-1}));
    exact(path, 200);
}

// The container promises a picture that the codec never returns.
void missingPictures(const fs::path& folder) {
    Fixture fixture;
    fixture.times = regular(240, 1001);
    fixture.silent = 100; // no other picture depends on it
    write(folder / "missing.mkv", fixture);
    auto reader = std::move(VideoReader::open(folder / "missing.mkv", 0)).value();
    for (const std::size_t before : {99u, 101u, 10u, 200u}) {
        CHECK(numberOf(*reader.read(before)) == static_cast<int>(before));
        const auto absent = reader.read(100);
        CHECK(!absent && absent.error() == Error::NoPicture); // never a neighbor instead
    }
    CHECK(numberOf(*reader.read(101)) == 101);

    fixture.silent = 96; // a keyframe, so decoding has to start at the one before
    write(folder / "missing-key.mkv", fixture);
    auto fallback = std::move(VideoReader::open(folder / "missing-key.mkv", 0)).value();
    const auto later = fallback.read(97);
    std::printf("after a missing keyframe: %s\n", later ? "picture" : name(later.error()).data());
    CHECK(later && later->index == 97);
}

void describesStreams(const fs::path& folder) {
    Fixture fixture;
    fixture.times = regular(30, 1001);
    fixture.rotation = 90;
    write(folder / "portrait.mp4", fixture);
    const auto info = probe(folder / "portrait.mp4");
    CHECK(info && info->streams.size() == 1);
    const auto& stream = info->streams[0];
    CHECK(stream.kind == StreamKind::Video && stream.codec == "mpeg4" && stream.decodable);
    CHECK(stream.width == fixtureWidth && stream.height == fixtureHeight && stream.rotation == 90);
    CHECK(stream.pixelFormat == "yuv420p" && stream.pixelAspect == Rational{1});
}

// Colors against the published formulas, then size and orientation.
void images(const fs::path& folder) {
    const auto first = [&](const Fixture& fixture, const char* file, int width, int height) {
        write(folder / file, fixture);
        auto reader = std::move(VideoReader::open(folder / file, 0)).value();
        const auto image = toImage(*reader.read(5), reader.info(), width, height);
        CHECK(image && image->pixels.size() == static_cast<std::size_t>(image->width * image->height));
        return *image;
    };
    Fixture fixture;
    fixture.codec = "ffv1";
    fixture.bFrames = 0;
    fixture.times = regular(10, 1001);
    fixture.blue = 100;
    fixture.red = 170;
    struct Case { int matrix; bool full; double kr, kb; };
    for (const auto& [matrix, full, kr, kb] : {Case{1, false, .2126, .0722}, {6, false, .299, .114}, {2, false, .299, .114},
                                               {9, false, .2627, .0593}, {1, true, .2126, .0722}}) {
        fixture.matrix = matrix;
        fixture.fullRange = full;
        const Image image = first(fixture, "color.mkv", 320, 176);
        CHECK(image.width == 320 && image.height == 176);
        const double y = full ? 128 : (128 - 16) * 255 / 219., scale = full ? 1 : 255 / 224.;
        const double b = (100 - 128) * scale, r = (170 - 128) * scale;
        const double red = y + 2 * (1 - kr) * r, blue = y + 2 * (1 - kb) * b;
        const double green = (y - kr * red - kb * blue) / (1 - kr - kb);
        const std::uint32_t pixel = image.pixels[320 * 10 + 10];
        const double got[] = {static_cast<double>(pixel >> 16 & 255), static_cast<double>(pixel >> 8 & 255),
                              static_cast<double>(pixel & 255)};
        const double want[] = {red, green, blue};
        for (int i = 0; i < 3; ++i)
            if (std::abs(got[i] - want[i]) > 2) {
                std::fprintf(stderr, "matrix %d range %d channel %d: %.0f instead of %.1f\n", matrix, full, i, got[i], want[i]);
                std::exit(1);
            }
    }
    // Where a file says that its colors lie. The middle of four pixels is at 0.5.
    fixture.matrix = 1;
    fixture.fullRange = false;
    fixture.blue = fixture.red = 80; // the light stays between 0 and 255
    fixture.ramp = 4;
    struct Lies { int place; double x, y; };
    for (const auto& [place, left, top] : {Lies{0, 0, .5}, {1, 0, .5}, {2, .5, .5}, {3, 0, 0}}) {
        fixture.place = place;
        const Image image = first(fixture, "place.mkv", 320, 176);
        double blueOff = 0, redOff = 0;
        int count = 0;
        for (int y = 2; y < 30; ++y) // above the blocks, before the ramp starts again
            for (int x = 50; x < 94; ++x, ++count) {
                const std::uint32_t pixel = image.pixels[static_cast<std::size_t>(y * 320 + x)];
                const double light = (128 - 16) * 255 / 219.;
                const double b = 80 + 4 * ((x - left) / 2 - 24), r = 80 + 4 * ((y - top) / 2);
                blueOff += (pixel & 255) - (light + 2 * (1 - .0722) * (b - 128) * 255 / 224);
                redOff += (pixel >> 16 & 255) - (light + 2 * (1 - .2126) * (r - 128) * 255 / 224);
            }
        std::printf("colors at place %d: %.2f and %.2f levels off\n", place, blueOff / count, redOff / count);
        CHECK(std::abs(blueOff / count) < .3 && std::abs(redOff / count) < .3); // half a pixel is 2 levels
    }
    fixture = {};
    fixture.times = regular(10, 1001);
    const auto light = [](const Image& image, int x, int y) {
        return (image.pixels[static_cast<std::size_t>(y * image.width + x)] & 255) > 128;
    };
    // Picture 5 has bits 0 and 2 set, in blocks around (48, 48) and (112, 48).
    for (const auto& [rotation, x0, y0, x1, y1] : {std::array{0, 48, 48, 80, 48}, {90, 127, 48, 127, 80},
                                                    {180, 271, 127, 239, 127}, {270, 48, 271, 48, 239}}) {
        fixture.rotation = rotation;
        const Image image = first(fixture, "turned.mp4", 1000, 1000);
        CHECK(image.width == (rotation % 180 ? 176 : 320) && image.height == (rotation % 180 ? 320 : 176));
        const auto size = inspect(folder / "turned.mp4");
        CHECK(size && size->width == image.width && size->height == image.height); // what an import uses as canvas
        CHECK(light(image, x0, y0) && !light(image, x1, y1));
    }
    const Image small = first(fixture, "turned.mp4", 100, 100); // turned by 270 degrees
    CHECK(small.width == 55 && small.height == 100);
    fixture.rotation = 0;
    fixture.pixelWidth = 2;
    const Image wide = first(fixture, "wide.mp4", 1000, 1000);
    CHECK(wide.width == 640 && wide.height == 176);
    const auto stretched = inspect(folder / "wide.mp4");
    CHECK(stretched && stretched->width == 640 && stretched->height == 176);
}

// One converter gives the same pictures as a new one for each, at any size.
void converterKeepsNothing(const fs::path& path) {
    auto reader = std::move(VideoReader::open(path, 0)).value();
    ImageConverter converter;
    std::size_t index = 0;
    for (const auto& [width, height] : {std::pair{320, 176}, {101, 99}, {320, 176}, {320, 176}, {33, 400}, {101, 99}}) {
        const auto picture = *reader.read(index++ * 7);
        for (const int rotation : {0, 90, 0, 180}) {
            StreamInfo info = reader.info();
            info.rotation = rotation;
            const auto kept = converter(picture, info, width, height), fresh = toImage(picture, info, width, height);
            CHECK(kept && fresh && kept->width == fresh->width && kept->height == fresh->height && kept->pixels == fresh->pixels);
            CHECK(kept->width <= width && kept->height <= height);
        }
    }
}

// The expected values come from a program that was written from ST 2084, STD-B67 and
// BT.2020 without this code.
void hdrColors() {
    using media::Tone;
    struct Case {
        Tone tone;
        std::array<std::uint16_t, 3> code; // red, green, blue
        std::array<double, 3> want;
    };
    const Case cases[] = {
        {{Tone::Pq, true}, {0, 0, 0}, {0, 0, 0}},
        {{Tone::Pq, true}, {9827, 9827, 9827}, {15.37, 15.37, 15.37}},       // 1 cd/m2
        {{Tone::Pq, true}, {33297, 33297, 33297}, {186.27, 186.27, 186.27}}, // 100, as far as nothing changes
        {{Tone::Pq, true}, {38055, 38055, 38055}, {226.58, 226.58, 226.58}}, // 203
        {{Tone::Pq, true}, {49271, 49271, 49271}, {255, 255, 255}},          // 1000
        {{Tone::Pq, true}, {65535, 65535, 65535}, {255, 255, 255}},          // 10000
        {{Tone::Pq, true}, {33297, 0, 0}, {218.3, 0, 0}},
        {{Tone::Pq, true}, {33297, 23397, 23397}, {214.3, 59.39, 80.8}},
        {{Tone::Pq, false}, {33297, 23397, 23397}, {186.27, 88.41, 88.41}},
        {{Tone::Hlg, true}, {13107, 13107, 13107}, {46.34, 46.34, 46.34}},
        {{Tone::Hlg, true}, {49151, 49151, 49151}, {226.61, 226.61, 226.61}},
        {{Tone::Hlg, true}, {65535, 65535, 65535}, {255, 255, 255}},
        {{Tone::Hlg, true}, {45875, 32768, 13107}, {223.74, 115.96, 20.22}},
    };
    for (const auto& [tone, code, want] : cases) {
        // Planes for green, blue and red, with room behind each line.
        std::vector<std::uint16_t> pixels(3 * 5 * 2, 0x7777);
        AVFrame frame{};
        frame.width = 3;
        frame.height = 2;
        for (std::size_t plane = 0; plane < 3; ++plane) {
            frame.data[plane] = reinterpret_cast<std::uint8_t*>(pixels.data() + 10 * plane);
            frame.linesize[plane] = 5 * 2;
            for (const std::size_t i : {0u, 1u, 2u, 5u, 6u, 7u}) pixels[10 * plane + i] = code[(plane + 1) % 3];
        }
        std::array<std::uint32_t, 6> out{};
        media::toned(frame, tone, media::planarRgb, out.data());
        for (const std::uint32_t pixel : out) {
            CHECK(pixel >> 24 == 255);
            for (std::size_t k = 0; k < 3; ++k) CHECK(std::abs(static_cast<double>(pixel >> (16 - 8 * k) & 255) - want[k]) <= .8);
        }
    }
    AVFrame frame{};
    frame.color_primaries = AVCOL_PRI_UNSPECIFIED;
    frame.color_trc = AVCOL_TRC_BT709;
    CHECK(media::toneOf(frame) == Tone{});
    frame.color_trc = AVCOL_TRC_SMPTE2084;
    CHECK(media::toneOf(frame) == (Tone{Tone::Pq, true}));
    frame.color_trc = AVCOL_TRC_ARIB_STD_B67;
    frame.color_primaries = AVCOL_PRI_BT709;
    CHECK(media::toneOf(frame) == (Tone{Tone::Hlg, false}));
}

// A thread that converted a picture has to be able to end.
void threadsEndAfterConverting(const fs::path& path) {
    auto reader = std::move(VideoReader::open(path, 0)).value();
    const auto picture = *reader.read(0);
    std::atomic<bool> ended = false;
    std::thread watched([&] {
        std::thread([&] { CHECK(toImage(picture, reader.info(), 100, 100)); }).join();
        ended = true;
    });
    for (int i = 0; i < 2000 && !ended; ++i) std::this_thread::sleep_for(std::chrono::milliseconds{10});
    if (!ended) {
        std::fprintf(stderr, "A thread that converted a picture never ended\n");
        std::fflush(stderr);
        __builtin_trap(); // a normal exit would wait as well
    }
    watched.join();
}

void refusals(const fs::path& folder, const fs::path& good) {
    CHECK(probe(folder / "missing.mp4").error() == Error::NotFound);
    CHECK(probe(folder).error() == Error::NotFound);
    std::ofstream(folder / "text.mp4") << "This is not a video.";
    CHECK(probe(folder / "text.mp4").error() == Error::UnsupportedMedia);
    std::ofstream(folder / "empty.mp4").flush();
    CHECK(!probe(folder / "empty.mp4"));
    CHECK(VideoReader::open(good, 7).error() == Error::InvalidArgument);
    CHECK(VideoReader::open(good, -1).error() == Error::InvalidArgument);

    ReadLimits small;
    small.pixels = 1000;
    const auto refused = VideoReader::open(good, 0, {}, small);
    CHECK(!refused || !std::move(VideoReader::open(good, 0, {}, small)).value().read(0));
    ReadLimits few;
    few.pictures = 5;
    auto limited = std::move(VideoReader::open(good, 0, {}, few)).value();
    CHECK(limited.read(40).error() == Error::LimitReached);
    CHECK(limited.read(48)); // the reader works again after an error
}

// Windows refuses to rename a file that is still open.
void cancelledOpensReleaseTheFile(const fs::path& good) {
    const auto moved = good.parent_path() / "renamed.mp4";
    int cancelled = 0;
    for (int i = 0; i < 400; ++i) {
        std::stop_source stop;
        std::atomic<bool> ready = false, opening = false; // starting a thread can take longer than opening
        std::jthread canceller([&] {
            ready = true;
            while (!opening) {}
            const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(i * 5);
            while (std::chrono::steady_clock::now() < end) {}
            stop.request_stop();
        });
        while (!ready) std::this_thread::yield();
        opening = true;
        if (!VideoReader::open(good, 0, stop.get_token())) ++cancelled;
        fs::rename(good, moved);
        fs::rename(moved, good);
    }
    std::printf("%d of 400 opens were cancelled\n", cancelled);
    CHECK(cancelled > 20);
}

void cancels(const fs::path& good) {
    std::stop_source stopped;
    stopped.request_stop();
    CHECK(probe(good, stopped.get_token()).error() == Error::Cancelled);
    CHECK(VideoReader::open(good, 0, stopped.get_token()).error() == Error::Cancelled);
    auto reader = std::move(VideoReader::open(good, 0)).value();
    CHECK(reader.read(200, stopped.get_token()).error() == Error::Cancelled);
    for (std::size_t i = 0; i < 60; ++i) {
        std::stop_source stop;
        std::jthread canceller([&] {
            std::this_thread::sleep_for(std::chrono::microseconds(i * 50));
            stop.request_stop();
        });
        const std::size_t index = i * 97 % 240;
        const auto picture = reader.read(index, stop.get_token());
        if (picture) CHECK(numberOf(*picture) == static_cast<int>(index));
        else CHECK(picture.error() == Error::Cancelled);
        // An interrupted request leaves nothing behind.
        const std::size_t next = i * 53 % 240;
        const auto after = reader.read(next);
        CHECK(after && numberOf(*after) == static_cast<int>(next));
    }
}

void interruptedReadsLeaveNothing(const fs::path& path) {
    const auto bytes = std::make_shared<Interrupting>(path);
    auto reader = std::move(VideoReader::open(MediaFile(path, bytes), 0)).value();
    const std::size_t last = reader.size() - 1;
    int interrupted = 0;
    for (const std::size_t during : {last, std::size_t{0}, last / 2})
        for (int at = 1; at < 40; ++at)
            for (const std::size_t next : {last, last - 1, std::size_t{0}, last / 2}) {
                CHECK(reader.read(during ? 0 : last)); // so that it has to jump
                bytes->stop = {};
                bytes->left = at;
                const auto stopped = reader.read(during, bytes->stop.get_token());
                interrupted += !stopped;
                CHECK(stopped || stopped.error() == Error::Cancelled);
                bytes->left = 0;
                const auto picture = reader.read(next);
                if (!picture) std::fprintf(stderr, "%s: read %d of picture %d, then %d: error %d\n", path.filename().string().c_str(), at, static_cast<int>(during), static_cast<int>(next), static_cast<int>(picture.error()));
                CHECK(picture && picture->index == next && numberOf(*picture) == static_cast<int>(next));
            }
    CHECK(interrupted > 0);
}

// A leased picture stays intact while the reader moves on.
void picturesAreImmutable(const fs::path& good) {
    auto reader = std::move(VideoReader::open(good, 0)).value();
    std::vector<Picture> kept;
    for (std::size_t i = 0; i < 60; ++i) kept.push_back(*reader.read(i * 4));
    for (std::size_t i = 0; i < kept.size(); ++i) CHECK(numberOf(kept[i]) == static_cast<int>(i * 4));
}

// T09: damaged input gives an error or a picture. It never crashes or hangs.
void damagedFiles(const fs::path& folder, const fs::path& good) {
    std::ifstream in(good, std::ios::binary);
    const std::string original{std::istreambuf_iterator<char>(in), {}};
    std::mt19937 random(11);
    int opened = 0, wrong = 0, errors = 0;
    for (int round = 0; round < 150; ++round) {
        std::string data = original;
        if (round % 3 == 0) data.resize(random() % data.size());
        else
            for (int i = 0; i < (round % 3 == 1 ? 4 : 400); ++i) data[random() % data.size()] = static_cast<char>(random());
        const auto path = folder / ("damaged" + good.extension().string());
        std::ofstream(path, std::ios::binary | std::ios::trunc) << data;
        const auto began = std::chrono::steady_clock::now();
        auto result = VideoReader::open(path, 0);
        if (result) {
            ++opened;
            VideoReader reader = std::move(result).value();
            for (int i = 0; i < 8; ++i) {
                const std::size_t index = random() % reader.size();
                const auto picture = reader.read(index);
                if (!picture) ++errors;
                else if (!picture->damaged && numberOf(*picture) != static_cast<int>(index)) ++wrong;
            }
        }
        CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(45));
    }
    std::printf("%s: %d of 150 damaged files opened, %d of %d requests failed, %d unflagged differences\n",
                good.extension().string().c_str(), opened, errors, opened * 8, wrong);
    CHECK(opened > 20);
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 5) {
        const Decoding decoding{true, std::atoi(argv[4])};
        auto opened = VideoReader::open(argv[1], videoStream(argv[1]), {}, patient, decoding);
        CHECK(opened);
        VideoReader reader = std::move(opened).value();
        CHECK(reader.read(0));
        if (!reader.accelerated()) return 77; // no such adapter, or a format it cannot decode
        exact(argv[1], static_cast<std::size_t>(std::atoi(argv[2])), std::atoi(argv[3]), decoding);
        sameAsSoftware(argv[1], decoding);
        return 0;
    }
    if (argc == 3) {
        const Decoding decoding{true, std::atoi(argv[2])};
        auto opened = VideoReader::open(argv[1], videoStream(argv[1]), {}, patient, decoding);
        CHECK(opened);
        VideoReader reader = std::move(opened).value();
        CHECK(reader.read(0));
        if (!reader.accelerated()) return 77;
        sameColors(argv[1], decoding);
        return 0;
    }
    if (argc == 4) {
        exact(argv[1], static_cast<std::size_t>(std::atoi(argv[2])), std::atoi(argv[3]));
        return 0;
    }
    const auto folder = fs::current_path() / "media-fixtures";
    fs::remove_all(folder);
    fs::create_directories(folder);
    Fixture fixture;
    fixture.times = regular(240, 1001);
    write(folder / "long.mp4", fixture);
    write(folder / "long.mkv", fixture);
    fixture.codec = "ffv1";
    fixture.bFrames = 0;
    write(folder / "lossless.mkv", fixture);
    for (const char* name : {"long.mp4", "long.mkv", "lossless.mkv"}) exact(folder / name, 240);
    timesAndRanges(folder);
    missingPictures(folder);
    describesStreams(folder);
    images(folder);
    hdrColors();
    converterKeepsNothing(folder / "long.mp4");
    threadsEndAfterConverting(folder / "long.mp4");
    exact(folder / "lossless.mkv", 240, 0, {true}); // no GPU decodes FFV1, so the CPU does
    exact(folder / "long.mp4", 240, 0, {true, 99}); // no such adapter
    refusals(folder, folder / "long.mp4");
    cancels(folder / "long.mp4");
    cancelledOpensReleaseTheFile(folder / "long.mp4");
    // With a sound beside it, the file is far larger than what FFmpeg reads at once.
    AudioFixture noise;
    for (std::int64_t i = 0; i < 2 * 8 * 48000; ++i) noise.samples.push_back(static_cast<float>(i * 7919 % 20011 - 10005) / 32768.f);
    write(folder / "noise.wav", noise);
    mux(folder / "both.mkv", {folder / "long.mkv", folder / "noise.wav"});
    for (const char* name : {"both.mkv", "lossless.mkv"}) interruptedReadsLeaveNothing(folder / name);
    picturesAreImmutable(folder / "long.mp4");
    damagedFiles(folder, folder / "long.mp4");
    damagedFiles(folder, folder / "long.mkv");
    fs::remove_all(folder);
}
