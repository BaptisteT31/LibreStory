// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <functional>
#include <span>
#include <stop_token>
#include <vector>

#include "core/result.hpp"
#include "core/edit/subtitles.hpp"
#include "core/runtime/service.hpp"

namespace librestory {

// The speech process needs instructions that x86 processors have since about 2013.
bool canHearSpeech();

// Writes down what is said, in another process that sees nothing but the model and the
// sound. Once stopped, it is ended, because it cannot give up in the middle.
class SpeechProcess {
public:
    static constexpr int rate = 16000; // samples a second, one channel

    explicit SpeechProcess(Services start) : start_(std::move(start)) {}

    // UnsupportedMedia if the file is no model.
    std::optional<Error> load(const std::filesystem::path& model, std::stop_token = {});
    // The words in this many samples, with times from the first one. Reads the sound in
    // order, at most 10 seconds at once, and hears it in parts that are cut where it is
    // quiet. The progress is from 0 to 1.
    Result<std::vector<Word>> hear(std::int64_t samples, const std::function<Result<std::vector<float>>(std::int64_t first, int count)>& read,
                                   const std::function<void(double)>& progress, std::stop_token = {});

private:
    Result<std::string> ask(std::uint32_t kind, const std::string& body, std::chrono::milliseconds limit, std::stop_token);
    Result<std::vector<Word>> hear(std::span<const float> sound, std::stop_token);

    Services start_;
    std::unique_ptr<Service> service_;
    std::uint64_t number_ = 0;
};

// The middle of the quietest fifth of a second within [first, last) of the sound.
std::size_t quietest(std::span<const float> sound, std::size_t first, std::size_t last);

} // namespace librestory
