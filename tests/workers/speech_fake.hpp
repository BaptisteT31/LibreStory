// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <thread>
#include <vector>

#include "tests/check.hpp"
#include "workers/speech/client.hpp"
#include "workers/speech/protocol.hpp"

namespace librestory {

// Hears a word in every loud part, and names it after its length in hundredths of a second.
class FakeSpeech : public Service {
public:
    struct Log {
        std::vector<std::size_t> parts; // samples of each request to hear
        int hang = -1;                  // the request that is never answered
        bool nonsense = false;
        int ended = 0;
    };
    explicit FakeSpeech(Log& log) : log_(log) {}
    ~FakeSpeech() override { ++log_.ended; }
    bool send(const void* data, std::size_t size) override {
        protocol::Header header;
        CHECK(size >= sizeof header);
        std::memcpy(&header, data, sizeof header);
        const std::string body(static_cast<const char*>(data) + sizeof header, size - sizeof header);
        CHECK(header.size == body.size() && header.size <= protocol::largestRequest);
        protocol::Reader in(body);
        std::string answer;
        std::uint32_t status = 0;
        switch (static_cast<protocol::SpeechRequest>(header.kind)) {
        case protocol::SpeechRequest::Load:
            if (in.get<std::uint64_t>() != 7) status = 1 + static_cast<std::uint32_t>(Error::UnsupportedMedia);
            break;
        case protocol::SpeechRequest::Sound:
            for (std::size_t i = 0; i < body.size() / 2; ++i) sound_.push_back(in.get<std::int16_t>());
            break;
        case protocol::SpeechRequest::Hear:
            if (static_cast<int>(log_.parts.size()) == log_.hang) return true;
            log_.parts.push_back(sound_.size());
            answer = log_.nonsense ? "\xff\xff\xff\xff" : hear();
            sound_.clear();
        }
        const protocol::Header reply{header.number, status, static_cast<std::uint32_t>(answer.size())};
        const auto* bytes = reinterpret_cast<const char*>(&reply);
        ready_.insert(ready_.end(), bytes, bytes + sizeof reply);
        ready_.insert(ready_.end(), answer.begin(), answer.end());
        return true;
    }
    std::optional<std::uint64_t> lend(const std::filesystem::path& file) override { return file.filename() == "model" ? 7 : file == "other" ? 8 : 0; }
    void cancel(std::uint64_t) override {}
    const void* shared(std::size_t) override { return nullptr; }
    Read receive(void* data, std::size_t size, std::chrono::milliseconds) override {
        if (ready_.size() < size) {
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            return Read::Waiting;
        }
        std::copy_n(ready_.begin(), size, static_cast<char*>(data));
        ready_.erase(ready_.begin(), ready_.begin() + static_cast<std::ptrdiff_t>(size));
        return Read::Done;
    }

private:
    std::string hear() const {
        protocol::Writer out;
        std::uint32_t count = 0;
        for (std::size_t i = 0; i < sound_.size();) {
            const std::size_t first = i;
            while (i < sound_.size() && std::abs(sound_[i]) > 3000) ++i;
            if (i > first) {
                out.put(static_cast<std::int64_t>(first * 1000 / SpeechProcess::rate)).put(static_cast<std::int64_t>(i * 1000 / SpeechProcess::rate)).put(std::to_string((i - first) * 100 / SpeechProcess::rate));
                ++count;
            }
            ++i;
        }
        return protocol::Writer().put(count).body + out.body;
    }
    Log& log_;
    std::vector<std::int16_t> sound_;
    std::deque<char> ready_;
};

} // namespace librestory
