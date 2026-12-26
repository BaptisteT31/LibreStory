// SPDX-License-Identifier: GPL-3.0-only
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <thread>

#include "platform/windows/service.hpp"
#include "tests/check.hpp"
#include "tests/media/fixture.hpp"
#include "tests/workers/mark.hpp"
#include "workers/media/client.hpp"

using namespace librestory;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

double since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

int shown(const Image& image) {
    std::vector<std::uint8_t> light;
    for (const auto pixel : image.pixels) light.push_back(static_cast<std::uint8_t>(pixel >> 8));
    return number(light.data(), image.width);
}

// Also when it was not refused, which error() alone answers with an exception.
template <class T>
bool refused(const Result<T>& result, Error error) { return !result && result.error() == error; }

} // namespace

int main(int argc, char** argv) {
    CHECK(argc == 3);
    const fs::path program = argv[1], faulty = argv[2];
    const fs::path folder = fs::temp_directory_path() / (L"librestory-worker-t\u00e9st-" + std::to_wstring(std::hash<std::string>{}(fs::current_path().string()))); // another build can run at the same time
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path video = folder / L"\u00e9t\u00e9.mkv", sound = folder / "sound.wav", both = folder / "both.mkv";
    Fixture picture;
    for (int i = 0; i < 60; ++i) picture.times.push_back(i * 1001);
    AudioFixture noise;
    for (std::int64_t i = 0; i < 2 * 96000; ++i) noise.samples.push_back(static_cast<float>(i * 7919 % 20011 - 10005) / 32768.f);
    write(folder / "plain.mkv", picture);
    fs::rename(folder / "plain.mkv", video);
    write(sound, noise);
    write(folder / "plain.mkv", picture);
    mux(both, {folder / "plain.mkv", sound});

    { // The same answers as inside this process.
        MediaProcess media([&] { return startService(program); });
        const auto source = media.inspect(both), local = inspect(both);
        CHECK(source && local && source->video && source->audio && source->frameRate == local->frameRate);
        CHECK(source->video->start == local->video->start && source->video->end == local->video->end);
        CHECK(source->audio->end == local->audio->end && source->audio->stream == local->audio->stream);
        CHECK(source->others.empty() && source->skippedStreams == 0);
        // More pictures and sounds, up to a limit of each.
        std::vector<fs::path> parts(5, folder / "plain.mkv");
        parts.insert(parts.end(), 9, sound);
        mux(folder / "many.mkv", parts);
        const auto many = media.inspect(folder / "many.mkv");
        CHECK(many && many->video->stream == 0 && many->audio->stream == 5 && many->pictures.size() == mostPictures - 1 && many->others.size() == mostSounds - 1 && many->skippedStreams == 2);
        for (std::size_t i = 0; i < many->pictures.size(); ++i)
            CHECK(many->pictures[i].stream == static_cast<int>(i) + 1 && many->pictures[i].start == many->video->start && many->pictures[i].end == many->video->end);
        for (std::size_t i = 0; i < many->others.size(); ++i)
            CHECK(many->others[i].stream == static_cast<int>(i) + 6 && many->others[i].start == many->audio->start && many->others[i].end == many->audio->end);
        auto remote = std::move(RemoteVideo::open(media, video, 0)).value();
        CHECK(remote.read(2, 10, 10)); // the shared memory grows after this
        CHECK(refused(remote.read(2, 0, 10), Error::InvalidArgument) && refused(remote.read(2, 9000, 9000), Error::LimitReached));
        for (const std::size_t i : {0u, 59u, 20u, 21u, 47u, 48u}) {
            const auto index = remote.indexAt(Rational(static_cast<std::int64_t>(i) * 1001 + 500, 30000));
            CHECK(index && *index == i);
            const auto image = remote.read(i, 4000, 4000);
            CHECK(image && image->width == fixtureWidth && image->height == fixtureHeight && shown(*image) == static_cast<int>(i));
            const auto small = remote.read(i, 50, 50); // knows what it was made from
            CHECK(small && small->width == 50 && small->fullWidth == fixtureWidth && small->fullHeight == fixtureHeight);
        }
        { // The GPU also works in there. Its pixels are recognized by their rounding.
            Fixture film;
            film.codec = "h264_mf";
            film.bFrames = 0;
            film.blue = 101;
            film.red = 173;
            film.times = picture.times;
            const auto path = folder / "film.mp4";
            write(path, film);
            auto here = std::move(VideoReader::open(path, 0, {}, {}, {.hardware = true})).value();
            const auto there = std::move(RemoteVideo::open(media, path, 0, {}, {}, {.hardware = true})).value().read(5, 211, 211);
            const auto mine = here.show(5, 211, 211);
            const auto cpu = toImage(*std::move(VideoReader::open(path, 0)).value().read(5), here.info(), 211, 211);
            CHECK(there && mine && cpu && there->pixels.size() == cpu->pixels.size());
            const bool telling = here.converted() && !std::equal(cpu->pixels.begin(), cpu->pixels.end(), mine->pixels);
            std::printf("GPU conversion: %s\n", telling ? "compared with the media process" : "not available, or not told apart");
            if (telling) CHECK(std::equal(there->pixels.begin(), there->pixels.end(), mine->pixels));
        }
        const auto small = remote.read(3, 100, 100);
        CHECK(small && small->width == 100 && small->height == 55);
        CHECK(refused(remote.indexAt(Rational{100}), Error::NoPicture) && refused(remote.read(60, 100, 100), Error::NoPicture));
        auto audio = std::move(RemoteAudio::open(media, sound, 0)).value();
        CHECK(audio.rate() == 48000 && audio.channels() == 2 && audio.start() == 0 && audio.end() == 96000);
        const auto block = audio.read(4000, 50000);
        CHECK(block && std::equal(block->samples.begin(), block->samples.end(), noise.samples.begin() + 8000));
        CHECK(refused(audio.read(95999, 2), Error::OutsideSource));
        CHECK(refused(media.inspect(folder / "none.mkv"), Error::NotFound));
        CHECK(refused(RemoteVideo::open(media, sound, 0), Error::InvalidArgument));
        CHECK(media.failures() == 0);

        // Each request gives its file back, also after an error. An open file cannot be renamed.
        const fs::path brief = folder / "brief.mkv", other = folder / "other.mkv";
        fs::copy_file(both, brief);
        CHECK(media.inspect(brief) && RemoteVideo::open(media, brief, 0) && RemoteAudio::open(media, brief, 1));
        CHECK(refused(RemoteVideo::open(media, brief, 1), Error::InvalidArgument));
        std::error_code busy;
        {
            const auto open = RemoteVideo::open(media, brief, 0);
            fs::rename(brief, other, busy);
            CHECK(open && busy);
        }
        fs::rename(brief, other);
        fs::resize_file(other, 0);
        CHECK(refused(media.inspect(other), Error::UnsupportedMedia) && fs::remove(other) && media.failures() == 0);

        // A closed process releases the files, and readers come back by themselves.
        media.close();
        fs::rename(video, folder / "moved.mkv");
        CHECK(refused(remote.read(5, 400, 400), Error::NotFound));
        fs::rename(folder / "moved.mkv", video);
        const auto again = remote.read(5, 400, 400);
        CHECK(again && shown(*again) == 5 && audio.read(0, 10) && media.failures() == 0);
        write(sound, AudioFixture{"pcm_s16le", std::vector<float>(2 * 1000), 0, 0}); // not possible while it is open
    }

    MediaProcess media([&] { return startService(faulty, {std::size_t{512} << 20}); });
    const auto named = [&](const char* name) {
        const fs::path file = folder / name;
        fs::copy_file(both, file, fs::copy_options::overwrite_existing);
        return file;
    };
    auto kept = std::move(RemoteVideo::open(media, both, 0)).value();
    const auto alive = [&] {
        const auto image = kept.read(7, 400, 400);
        CHECK(image && shown(*image) == 7);
    };
    alive();

    // Each fault is an error for its file and changes nothing for the others.
    int failures = 0;
    for (const char* fault : {"crash.mkv", "garbage.mkv", "partial.mkv"}) {
        const auto file = named(fault);
        const auto begun = Clock::now();
        CHECK(refused(media.inspect(file), Error::WorkerStopped) && media.failures() == ++failures);
        CHECK(since(begun) < 10000); // noticed, not timed out
        alive();
        CHECK(refused(RemoteVideo::open(media, file, 0), Error::WorkerStopped) && media.failures() == ++failures);
        alive();
        const auto start = Clock::now();
        CHECK(refused(media.inspect(file), Error::WorkerStopped) && media.failures() == failures); // refused without a try
        CHECK(since(start) < 50);
        alive();
    }
    const auto once = named("once.mkv");
    CHECK(openMark(folder / "once.mkv.mark"));
    CHECK(refused(RemoteVideo::open(media, once, 0), Error::WorkerStopped) && media.failures() == ++failures);
    CHECK(RemoteVideo::open(media, once, 0));

    // It can only read what it is given: no other file, no network, not this process.
    CHECK(_wputenv_s(L"LIBRESTORY_TEST_OWNER", std::to_wstring(GetCurrentProcessId()).c_str()) == 0);
    media.close();
    CHECK(media.inspect(named("escape.mkv")) && media.failures() == failures && !fs::exists(folder / "made.txt"));

    CHECK(refused(media.inspect(named("memory.mkv")), Error::LimitReached) && media.failures() == failures);
    alive();

    // A process that hangs is stopped after its limit, or soon after a cancel.
    const auto hang = named("hang.mkv");
    const ReadLimits brief{.open = std::chrono::milliseconds{200}};
    auto start = Clock::now();
    CHECK(refused(RemoteVideo::open(media, hang, 0, {}, brief), Error::WorkerStopped) && media.failures() == ++failures);
    std::printf("Hang noticed after %.0f ms\n", since(start));
    CHECK(since(start) < 8000);
    alive();
    std::stop_source stop;
    std::jthread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{200});
        stop.request_stop();
    });
    start = Clock::now();
    CHECK(refused(media.inspect(hang, stop.get_token()), Error::Cancelled) && media.failures() == ++failures);
    CHECK(since(start) > 150 && since(start) < 8000);
    alive();

    // A healthy process gives up a request and keeps its files.
    for (int i = 0; i < 100; ++i) {
        std::stop_source now;
        std::jthread cancel([&] { std::this_thread::sleep_for(std::chrono::microseconds{i * 30}); now.request_stop(); });
        const auto result = kept.read(static_cast<std::size_t>(i * 37 % 60), 400, 400, now.get_token());
        CHECK(result ? shown(*result) == i * 37 % 60 : result.error() == Error::Cancelled);
        alive();
    }
    CHECK(media.failures() == failures);
    // The request itself reaches the process: this file waits before it opens, and
    // would open normally.
    const auto slow = named("slow.mkv");
    CHECK(media.inspect(slow));
    const auto slower = named("slower.mkv"); // so long that the cancel comes first on a busy computer too
    std::stop_source enough;
    std::jthread soon([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
        enough.request_stop();
    });
    CHECK(refused(media.inspect(slower, enough.get_token()), Error::Cancelled) && media.failures() == failures);
    CHECK(media.inspect(slow)); // and only that one is cancelled
    alive();

    MediaProcess absent([&] { return startService(folder / "none.exe"); });
    CHECK(refused(absent.inspect(both), Error::WorkerStopped) && refused(absent.inspect(both), Error::WorkerStopped));

    start = Clock::now();
    for (int i = 0; i < 10; ++i) {
        media.close();
        CHECK(media.inspect(both));
    }
    std::printf("Start and one file: %.0f ms\n", since(start) / 10);
    media.close();
    fs::remove_all(folder);
}
