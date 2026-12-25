// SPDX-License-Identifier: GPL-3.0-only
#include "workers/speech/client.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>

#include "platform/windows/service.hpp"
#include "tests/check.hpp"
#include "tests/workers/speech_fake.hpp"

using namespace librestory;

namespace {

constexpr int rate = SpeechProcess::rate;

void cutsWhereItIsQuiet() {
    std::mt19937 random(9);
    std::vector<float> sound(static_cast<std::size_t>(rate) * 200);
    for (float& value : sound) value = static_cast<float>(static_cast<int>(random() % 200) - 100) / 10000;
    std::vector<Word> expected;
    for (std::size_t at = 8000; at < sound.size() - 2 * rate;) {
        if (at > 100u * rate && at < 160u * rate) at = 160u * rate; // a minute without a voice
        const std::size_t length = rate / 100 * (20 + random() % 80);
        for (std::size_t i = at; i < at + length; ++i) sound[i] = i % 2 ? .5f : -.5f;
        expected.push_back({static_cast<std::int64_t>(at * 1000 / rate), static_cast<std::int64_t>((at + length) * 1000 / rate), std::to_string(length * 100 / rate)});
        at += length + rate / 100 * (3 + (random() % 8 == 0 ? 40 : random() % 10));
    }
    const auto read = [&](std::int64_t first, int count) -> Result<std::vector<float>> {
        CHECK(count > 0 && count <= 10 * rate && first >= 0 && first + count <= static_cast<std::int64_t>(sound.size()));
        return std::vector<float>(sound.begin() + first, sound.begin() + first + count);
    };
    FakeSpeech::Log log;
    SpeechProcess speech([&] { return std::make_unique<FakeSpeech>(log); });
    CHECK(speech.hear(rate, read, {}).error() == Error::WorkerStopped); // without a model
    CHECK(speech.load("missing") == Error::NotFound && speech.load("other") == Error::UnsupportedMedia && !speech.load("model"));
    std::vector<double> steps;
    const auto words = speech.hear(static_cast<std::int64_t>(sound.size()), read, [&](double share) { steps.push_back(share); });
    CHECK(words && words->size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) // no word was cut, and each is in its place
        CHECK((*words)[i].text == expected[i].text && std::abs((*words)[i].start - expected[i].start) <= 1 && std::abs((*words)[i].end - expected[i].end) <= 1);
    CHECK(std::ranges::is_sorted(steps) && steps.back() == 1 && log.parts.size() >= 5);
    for (const std::size_t part : log.parts) CHECK(part <= 40u * rate);

    // Nothing is asked about silence, and a short sound is made longer.
    log.parts.clear();
    std::ranges::fill(sound, .0005f);
    CHECK(speech.hear(static_cast<std::int64_t>(sound.size()), read, {})->empty() && log.parts.empty());
    std::ranges::fill(sound, .5f);
    const auto brief = speech.hear(rate / 10, read, {});
    CHECK(brief && brief->size() == 1 && brief->front() == (Word{0, 100, "10"}) && log.parts == std::vector<std::size_t>{rate});
    CHECK(speech.hear(0, read, {})->empty());
    CHECK(speech.hear(rate, [](std::int64_t, int) -> Result<std::vector<float>> { return Error::NoPicture; }, {}).error() == Error::NoPicture);

    // A process that hangs is ended as soon as someone asks for it.
    log.hang = static_cast<int>(log.parts.size());
    log.ended = 0;
    std::stop_source stop;
    const auto start = std::chrono::steady_clock::now();
    std::jthread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        stop.request_stop();
    });
    CHECK(speech.hear(rate, read, {}, stop.get_token()).error() == Error::Cancelled && log.ended == 1);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds{2});
    log.hang = -1;
    log.nonsense = true;
    CHECK(!speech.load("model") && speech.hear(rate, read, {}).error() == Error::WorkerStopped && log.ended == 2);
}

std::string plain(const std::vector<Word>& words) {
    std::string text;
    for (const Word& word : words) {
        for (const char c : word.text)
            if (std::isalpha(static_cast<unsigned char>(c))) text += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        text += ' ';
    }
    return text;
}

// The recording that whisper.cpp has for its own tests, with the real model.
void hearsAVoice(const std::filesystem::path& program, const std::filesystem::path& folder) {
    const auto model = folder / "models" / "ggml-parakeet-tdt-0.6b-v3-q8_0.bin", voice = folder / "whisper.cpp" / "samples" / "jfk.wav";
    const Services start = [&] { return startService(program); };
    if (!canHearSpeech() || !std::filesystem::exists(voice)) return void(std::puts("No voice to hear"));
    SpeechProcess speech(start);
    CHECK(speech.load(voice) == Error::UnsupportedMedia); // not a model, and the process survives
    if (!std::filesystem::exists(model)) return void(std::puts("No model"));
    auto before = std::chrono::steady_clock::now();
    const auto since = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - std::exchange(before, std::chrono::steady_clock::now())).count(); };
    CHECK(!speech.load(model));
    std::printf("Loaded in %.1f s\n", since());
    std::ifstream file(voice, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
    std::vector<float> sound;
    for (std::size_t i = bytes.find("data") + 8; i + 1 < bytes.size(); i += 2) {
        std::int16_t value;
        std::memcpy(&value, bytes.data() + i, 2);
        sound.push_back(static_cast<float>(value) / 32768);
    }
    const auto read = [&](std::int64_t first, int count) -> Result<std::vector<float>> { return std::vector<float>(sound.begin() + first, sound.begin() + first + count); };
    for (int round = 0; round < 2; ++round) { // nothing of the first one stays
        const auto words = speech.hear(static_cast<std::int64_t>(sound.size()), read, {});
        CHECK(words);
        std::printf("%.1f s of voice in %.1f s: %s\n", static_cast<double>(sound.size()) / rate, since(), plain(*words).c_str());
        CHECK(plain(*words) == "and so my fellow americans ask not what your country can do for you ask what you can do for your country ");
        CHECK(words->front().start < 1000 && words->back().end > 9000 && words->back().end <= 11000);
    }
}

} // namespace

int main(int argc, char** argv) {
    cutsWhereItIsQuiet();
    if (argc == 3) hearsAVoice(argv[1], argv[2]);
}
