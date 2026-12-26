// SPDX-License-Identifier: GPL-3.0-only
#include "workers/media/serve.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <new>
#include <thread>

#include "engine/media/media.hpp"
#include "workers/media/protocol.hpp"

namespace librestory {
namespace {

using namespace protocol;

struct Refused { Error error; };

template <class T>
T take(Result<T> result) {
    if (!result) throw Refused{result.error()};
    return std::move(result).value();
}

std::filesystem::path decodePath(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// Turns cancelled request numbers into a stop token for the current one.
class Cancels {
public:
    std::stop_token begin(std::uint64_t number) {
        const std::lock_guard lock(mutex_);
        current_ = number;
        source_ = {};
        if (cancelled_ == number) source_.request_stop(); // it overtook the request
        return source_.get_token();
    }
    void cancel(std::uint64_t number) {
        const std::lock_guard lock(mutex_);
        cancelled_ = number;
        if (current_ == number) source_.request_stop();
    }

private:
    std::mutex mutex_;
    std::uint64_t current_ = 0, cancelled_ = 0;
    std::stop_source source_;
};

class Server {
public:
    Server(void* shared, std::function<void(const std::string&)> hook) : shared_(shared), hook_(std::move(hook)) {}

    std::string answer(Request kind, Reader in, std::stop_token stop) {
        Writer out;
        switch (kind) {
        case Request::Inspect: {
            const auto [file, limits] = source(in);
            in.finish();
            const auto media = take(inspect(file, stop, limits));
            for (const auto& extent : {media.video, media.audio}) {
                out.put<std::uint8_t>(extent.has_value());
                if (extent) out.put(extent->stream).put(extent->start).put(extent->end);
            }
            for (const auto* more : {&media.pictures, &media.others}) {
                out.put(static_cast<std::uint8_t>(more->size()));
                for (const auto& extent : *more) out.put(extent.stream).put(extent.start).put(extent.end);
            }
            out.put(media.frameRate).put(media.width).put(media.height).put<std::uint8_t>(media.still).put(media.skippedStreams);
            break;
        }
        case Request::OpenVideo: {
            const auto [file, limits] = source(in);
            const int stream = in.get<std::int32_t>();
            const bool hardware = in.flag();
            in.finish();
            auto reader = take(VideoReader::open(file, stream, stop, limits, {.hardware = hardware}));
            const auto [width, height] = displaySize(reader.info());
            out.put(++last_).put(static_cast<std::uint64_t>(reader.size())).put(static_cast<std::int32_t>(width)).put(static_cast<std::int32_t>(height));
            videos_.emplace(last_, std::move(reader));
            break;
        }
        case Request::FindPicture: {
            auto& reader = find(videos_, in.get<std::uint64_t>());
            const auto index = reader.indexAt(in.rational());
            in.finish();
            out.put<std::uint8_t>(index.has_value()).put(static_cast<std::uint64_t>(index.value_or(0)));
            break;
        }
        case Request::ReadImage: {
            auto& reader = find(videos_, in.get<std::uint64_t>());
            const auto index = in.get<std::uint64_t>();
            const int width = in.get<std::int32_t>(), height = in.get<std::int32_t>();
            in.finish();
            const auto image = take(reader.show(static_cast<std::size_t>(index), width, height, stop));
            out.put(image.width).put(image.height).put<std::uint8_t>(image.transparent);
            // Never larger than asked, so the owner made enough of it ready.
            std::memcpy(shared_, image.pixels, std::size_t{4} * static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height));
            break;
        }
        case Request::OpenAudio: {
            const auto [file, limits] = source(in);
            const int stream = in.get<std::int32_t>();
            in.finish();
            auto reader = take(AudioReader::open(file, stream, stop, limits));
            out.put(++last_).put(reader.rate()).put(reader.channels()).put(reader.start()).put(reader.end());
            audios_.emplace(last_, std::move(reader));
            break;
        }
        case Request::ReadSamples: {
            auto& reader = find(audios_, in.get<std::uint64_t>());
            const auto first = in.get<std::int64_t>();
            const int count = in.get<std::int32_t>();
            in.finish();
            const auto block = take(reader.read(first, count, stop));
            out.put<std::uint8_t>(block.damaged);
            out.body.append(reinterpret_cast<const char*>(block.samples.data()), block.samples.size() * sizeof(float));
            break;
        }
        case Request::Close: {
            const auto id = in.get<std::uint64_t>();
            in.finish();
            videos_.erase(id);
            audios_.erase(id);
            break;
        }
        default: throw Malformed();
        }
        if (out.body.size() > largestAnswer) throw Refused{Error::LimitReached};
        return std::move(out.body);
    }

private:
    std::pair<MediaFile, ReadLimits> source(Reader& in) {
        const std::string path = in.string();
        auto bytes = ServiceEnd::borrowed(in.get<std::uint64_t>());
        ReadLimits limits;
        limits.open = std::chrono::milliseconds{in.get<std::int64_t>()};
        limits.request = std::chrono::milliseconds{in.get<std::int64_t>()};
        if (hook_) hook_(path);
        return {MediaFile(decodePath(path), std::move(bytes)), limits};
    }
    template <class T>
    static T& find(std::map<std::uint64_t, T>& open, std::uint64_t id) {
        const auto found = open.find(id);
        if (found == open.end()) throw Refused{Error::InvalidArgument};
        return found->second;
    }

    void* shared_;
    std::function<void(const std::string&)> hook_;
    std::uint64_t last_ = 0;
    std::map<std::uint64_t, VideoReader> videos_;
    std::map<std::uint64_t, AudioReader> audios_;
};

} // namespace

int serveMedia(ServiceEnd& end, const std::function<void(ServiceEnd&, const std::string&)>& hook) {
    Cancels cancels;
    // Ends with the process, because its read cannot be interrupted.
    std::thread([&] {
        while (const auto number = end.cancelled()) cancels.cancel(number);
    }).detach();
    Server server(end.shared(), [&](const std::string& path) {
        if (hook) hook(end, path);
    });
    std::string body;
    for (Header header; end.receive(&header, sizeof header);) {
        if (header.size > largestRequest) std::_Exit(2);
        body.resize(header.size);
        if (!end.receive(body.data(), body.size())) break;
        const auto stop = cancels.begin(header.number);
        std::string answer;
        std::uint32_t status = 0;
        try {
            answer = server.answer(static_cast<Request>(header.kind), Reader(body), stop);
        } catch (const Refused& refused) {
            status = 1 + static_cast<std::uint32_t>(refused.error);
        } catch (const std::bad_alloc&) {
            status = 1 + static_cast<std::uint32_t>(Error::LimitReached);
        } catch (const std::exception&) {
            status = 1 + static_cast<std::uint32_t>(Error::InvalidArgument);
        }
        const Header reply{header.number, status, static_cast<std::uint32_t>(answer.size())};
        if (!end.send(&reply, sizeof reply) || !end.send(answer.data(), answer.size())) break;
    }
    std::_Exit(0); // the other thread still waits
}

} // namespace librestory
