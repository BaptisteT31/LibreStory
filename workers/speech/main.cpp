// SPDX-License-Identifier: GPL-3.0-only
// Writes down what a voice says, in a process of its own. Not started by hand.
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "core/result.hpp"
#include "parakeet.h"
#include "platform/windows/service.hpp"
#include "workers/speech/protocol.hpp"

namespace {

using namespace librestory;
using namespace librestory::protocol;

struct Free {
    void operator()(parakeet_context* context) const { parakeet_free(context); }
};
using Model = std::unique_ptr<parakeet_context, Free>;

struct Refused {
    Error error;
};

struct File {
    std::shared_ptr<ByteSource> bytes;
    std::int64_t at = 0;
};

Model load(std::shared_ptr<ByteSource> bytes) {
    if (!bytes) throw Refused{Error::NotFound};
    File file{std::move(bytes)};
    parakeet_model_loader loader{};
    loader.context = &file;
    loader.read = [](void* context, void* target, std::size_t size) {
        auto& from = *static_cast<File*>(context);
        std::size_t done = 0;
        while (done < size) {
            const int read = from.bytes->read(from.at, static_cast<char*>(target) + done, static_cast<int>(std::min<std::size_t>(size - done, 1u << 24)));
            if (read <= 0) break;
            from.at += read;
            done += static_cast<std::size_t>(read);
        }
        return done;
    };
    loader.eof = [](void* context) {
        auto& from = *static_cast<File*>(context);
        return from.at >= from.bytes->size();
    };
    loader.close = [](void*) {};
    parakeet_context_params how = parakeet_context_default_params();
    how.use_gpu = false;
    Model model(parakeet_init_with_params(&loader, how));
    if (!model) throw Refused{Error::UnsupportedMedia};
    return model;
}

std::string hear(parakeet_context& model, const std::vector<float>& sound) {
    parakeet_full_params how = parakeet_full_default_params(PARAKEET_SAMPLING_GREEDY);
    // Its threads wait for each other all the time, so slow cores would only hold up
    // the fast ones.
    how.n_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u));
    how.no_context = true;
    if (parakeet_full(&model, how, sound.data(), static_cast<int>(sound.size()))) throw Refused{Error::LimitReached};

    struct Heard {
        std::int64_t start, end;
        std::string text;
    };
    std::vector<Heard> words;
    for (int segment = 0; segment < parakeet_full_n_segments(&model); ++segment)
        for (int i = 0; i < parakeet_full_n_tokens(&model, segment); ++i) {
            const auto token = parakeet_full_get_token_data(&model, segment, i);
            if (token.id == parakeet_token_unk(&model)) continue;
            const char* piece = parakeet_token_to_str(&model, token.id);
            std::string text(static_cast<std::size_t>(std::max(0, parakeet_token_to_text(piece, false, nullptr, 0))) + 1, '\0');
            parakeet_token_to_text(piece, false, text.data(), static_cast<int>(text.size()));
            text.pop_back();
            const bool apart = text.starts_with(' ');
            if (apart) text.erase(0, 1);
            if (text.empty()) continue;
            // French has a space before a question mark, which stays with its word.
            const bool mark = std::ranges::all_of(text, [](unsigned char c) { return std::ispunct(c); });
            if (words.empty() || (apart && !mark)) {
                words.push_back({token.t0 * 10, token.t1 * 10, std::move(text)});
            } else {
                words.back().text += (apart ? " " : "") + text;
                words.back().end = std::max<std::int64_t>(words.back().end, token.t1 * 10);
            }
        }
    Writer out;
    out.put(static_cast<std::uint32_t>(words.size()));
    for (const Heard& word : words) out.put(word.start).put(word.end).put(word.text);
    return std::move(out.body);
}

} // namespace

int main() {
    const auto end = ServiceEnd::connect(commandLine());
    if (!end) return 1;
    // Windows slows down programs without a window, here by five times and more.
    PROCESS_POWER_THROTTLING_STATE speed{PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0};
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &speed, sizeof speed);
    parakeet_log_set([](ggml_log_level, const char*, void*) {}, nullptr);

    Model model;
    std::vector<float> sound;
    std::string body;
    for (Header header; end->receive(&header, sizeof header);) {
        if (header.size > largestRequest) return 2;
        body.resize(header.size);
        if (!end->receive(body.data(), body.size())) break;
        std::string answer;
        std::uint32_t status = 0;
        try {
            Reader in(body);
            switch (static_cast<SpeechRequest>(header.kind)) {
            case SpeechRequest::Load: {
                const auto lent = in.get<std::uint64_t>();
                in.finish();
                model = load(ServiceEnd::borrowed(lent));
                break;
            }
            case SpeechRequest::Sound:
                for (std::size_t i = 0; i < body.size() / 2; ++i) sound.push_back(static_cast<float>(in.get<std::int16_t>()) / 32768);
                in.finish();
                break;
            case SpeechRequest::Hear:
                in.finish();
                if (!model || sound.empty()) throw Refused{Error::InvalidArgument};
                answer = hear(*model, sound);
                sound.clear();
                break;
            default: throw Malformed();
            }
        } catch (const Refused& refused) {
            status = 1 + static_cast<std::uint32_t>(refused.error);
        } catch (const std::bad_alloc&) {
            status = 1 + static_cast<std::uint32_t>(Error::LimitReached);
        } catch (const std::exception&) {
            status = 1 + static_cast<std::uint32_t>(Error::InvalidArgument);
        }
        const Header reply{header.number, status, static_cast<std::uint32_t>(answer.size())};
        if (!end->send(&reply, sizeof reply) || !end->send(answer.data(), answer.size())) break;
    }
    std::_Exit(0);
}
