// SPDX-License-Identifier: GPL-3.0-only
// Plays one second of digital silence on the default device and reads its clock.
#include <chrono>
#include <thread>
#include <vector>

#include "platform/windows/sound_output.hpp"
#include "tests/check.hpp"

int main() {
    using namespace librestory;
    using Clock = std::chrono::steady_clock;
    const PlaybackPriority priority;
    const auto output = openWindowsSound(48000);
    if (!output) return 77; // no sound device
    const std::vector<std::int16_t> silence(SoundOutput::blockSize * 2);
    std::int64_t written = 0, before = 0;
    while (output->write(silence.data(), SoundOutput::blockSize)) written += SoundOutput::blockSize;
    CHECK(written > 4800 && written < 24000);
    CHECK(output->played() == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
    CHECK(output->played() == 0); // the clock waits for start()
    output->start();
    const auto started = Clock::now();
    while (before < 48000) {
        CHECK(Clock::now() - started < std::chrono::seconds{5});
        while (written < 57600 && output->write(silence.data(), SoundOutput::blockSize)) written += SoundOutput::blockSize;
        const std::int64_t now = output->played();
        CHECK(now >= before && now <= written);
        before = now;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    std::printf("48,000 samples in %lld ms\n", static_cast<long long>(took));
    CHECK(took > 900);
}
