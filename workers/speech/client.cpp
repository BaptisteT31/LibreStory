// SPDX-License-Identifier: GPL-3.0-only
#include "workers/speech/client.hpp"

#include <algorithm>
#include <cmath>

#include "workers/media/exchange.hpp"
#include "workers/speech/protocol.hpp"

namespace librestory {
namespace {

using namespace protocol;

static_assert(SpeechProcess::rate == speechRate);

// The model hears whole sentences better, but its memory grows with the length.
constexpr std::size_t least = 20 * speechRate, most = 40 * speechRate;
constexpr float silent = .001f; // 60 dB below full scale, less than the noise of a quiet room

} // namespace

bool canHearSpeech() {
#if defined(__x86_64__)
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("f16c") && __builtin_cpu_supports("bmi2");
#else
    return false;
#endif
}

std::size_t quietest(std::span<const float> sound, std::size_t first, std::size_t last) {
    constexpr std::size_t width = speechRate / 5;
    last = std::min(last, sound.size());
    if (last <= first + width) return last;
    // Sums that only grow lose nothing at this length.
    double now = 0;
    const auto power = [&](std::size_t i) { return static_cast<double>(sound[i]) * static_cast<double>(sound[i]); };
    for (std::size_t i = first; i < first + width; ++i) now += power(i);
    double lowest = now;
    std::size_t best = first;
    for (std::size_t i = first + 1; i + width <= last; ++i) {
        now += power(i + width - 1) - power(i - 1);
        if (now < lowest) lowest = now, best = i;
    }
    return best + width / 2;
}

Result<std::string> SpeechProcess::ask(std::uint32_t kind, const std::string& body, std::chrono::milliseconds limit, std::stop_token stop) {
    if (stop.stop_requested()) return Error::Cancelled;
    if (!service_) return Error::WorkerStopped;
    bool cancelled = false;
    auto answer = exchange(service_, {++number_, kind, static_cast<std::uint32_t>(body.size())}, body, limit, {}, stop, cancelled);
    if (!answer) return cancelled ? Error::Cancelled : Error::WorkerStopped;
    if (answer->status) return static_cast<Error>(answer->status - 1);
    return std::move(answer->body);
}

std::optional<Error> SpeechProcess::load(const std::filesystem::path& model, std::stop_token stop) {
    service_ = start_();
    if (!service_) return Error::WorkerStopped;
    const auto lent = service_->lend(model);
    if (!lent) return Error::WorkerStopped;
    if (!*lent) return Error::NotFound;
    const auto answer = ask(static_cast<std::uint32_t>(SpeechRequest::Load), Writer().put(*lent).body, std::chrono::minutes{5}, stop);
    if (!answer) return answer.error();
    return std::nullopt;
}

Result<std::vector<Word>> SpeechProcess::hear(std::span<const float> sound, std::stop_token stop) {
    for (std::size_t at = 0; at < sound.size();) {
        const std::size_t count = std::min<std::size_t>(sound.size() - at, 1u << 15);
        Writer out;
        for (std::size_t i = at; i < at + count; ++i) out.put(static_cast<std::int16_t>(std::lround(std::clamp(sound[i], -1.f, 1.f) * 32767)));
        if (const auto taken = ask(static_cast<std::uint32_t>(SpeechRequest::Sound), out.body, std::chrono::seconds{30}, stop); !taken) return taken.error();
        at += count;
    }
    const auto answer = ask(static_cast<std::uint32_t>(SpeechRequest::Hear), {}, std::chrono::minutes{10}, stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        std::vector<Word> words;
        const auto length = static_cast<std::int64_t>(sound.size() * 1000 / speechRate);
        std::int64_t last = 0;
        for (auto left = in.get<std::uint32_t>(); left; --left) {
            Word word{in.get<std::int64_t>(), in.get<std::int64_t>(), in.string()};
            last = word.start = std::clamp(word.start, last, length);
            word.end = std::clamp(word.end, word.start, length);
            words.push_back(std::move(word));
        }
        in.finish();
        return words;
    } catch (const Malformed&) {
        service_.reset();
        return Error::WorkerStopped;
    }
}

Result<std::vector<Word>> SpeechProcess::hear(std::int64_t samples, const std::function<Result<std::vector<float>>(std::int64_t, int)>& read,
                                              const std::function<void(double)>& progress, std::stop_token stop) {
    std::vector<Word> words;
    std::vector<float> sound; // from here on
    for (std::int64_t at = 0; at < samples;) {
        while (sound.size() < most && at + static_cast<std::int64_t>(sound.size()) < samples) {
            const std::int64_t from = at + static_cast<std::int64_t>(sound.size());
            const int count = static_cast<int>(std::min<std::int64_t>({samples - from, 10 * speechRate, static_cast<std::int64_t>(most - sound.size())}));
            const auto more = read(from, count);
            if (!more) return more.error();
            if (more->size() != static_cast<std::size_t>(count)) return Error::InvalidArgument;
            sound.insert(sound.end(), more->begin(), more->end());
        }
        const std::size_t part = at + static_cast<std::int64_t>(sound.size()) == samples ? sound.size() : quietest(sound, least, most);
        if (std::any_of(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(part), [](float value) { return std::abs(value) > silent; })) {
            std::vector<float> now(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(part));
            now.resize(std::max<std::size_t>(now.size(), speechRate)); // too little to be heard on its own
            const auto heard = hear(now, stop);
            if (!heard) return heard.error();
            for (Word word : *heard) {
                word.start += at * 1000 / speechRate;
                word.end += at * 1000 / speechRate;
                words.push_back(std::move(word));
            }
        }
        sound.erase(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(part));
        at += static_cast<std::int64_t>(part);
        if (progress) progress(static_cast<double>(at) / static_cast<double>(samples));
    }
    return words;
}

} // namespace librestory
