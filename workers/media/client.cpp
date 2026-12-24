// SPDX-License-Identifier: GPL-3.0-only
#include "workers/media/client.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

#include "workers/media/protocol.hpp"

namespace librestory {
namespace {

using namespace protocol;

std::string describe(const std::filesystem::path& path, std::uint64_t lent, const ReadLimits& limits) {
    const auto text = path.u8string();
    Writer out;
    out.put(std::string(text.begin(), text.end()));
    out.put(lent).put(static_cast<std::int64_t>(limits.open.count())).put(static_cast<std::int64_t>(limits.request.count()));
    return std::move(out.body);
}

constexpr std::uint32_t code(Request kind) { return static_cast<std::uint32_t>(kind); }

constexpr int refusedAfter = 2; // stops

} // namespace

Error MediaProcess::stopped(const std::filesystem::path& file) {
    service_.reset();
    ++failures_;
    ++strikes_[file];
    return Error::WorkerStopped;
}

std::optional<Error> MediaProcess::start(const std::filesystem::path& file) {
    if (strikes(file) >= refusedAfter) return Error::WorkerStopped;
    if (service_) return std::nullopt;
    service_ = start_();
    if (!service_) return Error::WorkerStopped; // not the fault of the file
    ++generation_;
    return std::nullopt;
}

Result<std::uint64_t> MediaProcess::lend(const std::filesystem::path& file, std::stop_token stop) {
    if (stop.stop_requested()) return Error::Cancelled;
    if (const auto error = start(file)) return *error;
    const auto lent = service_->lend(file);
    if (!lent) return stopped(file);
    if (!*lent) return Error::NotFound;
    return *lent;
}

Result<std::string> MediaProcess::ask(std::uint32_t kind, const std::string& body, const std::filesystem::path& file,
                                      std::chrono::milliseconds limit, std::stop_token stop) {
    using Clock = std::chrono::steady_clock;
    if (stop.stop_requested()) return Error::Cancelled;
    if (body.size() > largestRequest) return Error::InvalidArgument;
    if (const auto error = start(file)) return *error;
    const Header header{++number_, kind, static_cast<std::uint32_t>(body.size())};
    std::string message(reinterpret_cast<const char*>(&header), sizeof header);
    message += body;
    if (!service_->send(message.data(), message.size())) return stopped(file);

    // The process watches its own limits. This one is for a process that hangs.
    auto deadline = Clock::now() + limit + grace;
    bool cancelled = false;
    const auto receive = [&](void* data, std::size_t size) {
        while (true) {
            const auto read = service_->receive(data, size, std::chrono::milliseconds{10});
            if (read != Service::Read::Waiting) return read;
            if (stop.stop_requested() && !cancelled) {
                cancelled = true;
                service_->cancel(header.number);
                deadline = std::min(deadline, Clock::now() + grace);
            }
            if (Clock::now() > deadline) return read;
        }
    };
    Header reply{};
    std::string answer;
    // The process may still write into these, so it ends before they do.
    auto read = receive(&reply, sizeof reply);
    if (read == Service::Read::Done) {
        if (reply.number != header.number || reply.size > largestAnswer ||
            reply.kind > 1 + static_cast<std::uint32_t>(Error::WorkerStopped))
            return stopped(file);
        answer.resize(reply.size);
        if (reply.size) read = receive(answer.data(), answer.size());
    }
    if (read != Service::Read::Done) {
        const Error error = stopped(file);
        if (!cancelled) return error;
        --strikes_[file]; // slow to give up, which says little about the file
        return Error::Cancelled;
    }
    if (reply.kind) return static_cast<Error>(reply.kind - 1);
    return answer;
}

Result<MediaSource> MediaProcess::inspect(const std::filesystem::path& file, std::stop_token stop, const ReadLimits& limits) {
    const auto lent = lend(file, stop);
    if (!lent) return lent.error();
    const auto answer = ask(code(Request::Inspect), describe(file, *lent, limits), file, limits.open * static_cast<int>(2 + mostSounds), stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        MediaSource source;
        const auto extent = [&] {
            const int stream = in.get<std::int32_t>();
            const Rational start = in.rational(), end = in.rational();
            if (stream < 0 || end <= start) throw Malformed();
            return StreamExtent{stream, start, end};
        };
        if (in.flag()) source.video = extent();
        if (in.flag()) source.audio = extent();
        const std::size_t others = in.get<std::uint8_t>();
        if (others >= mostSounds || (others && !source.audio)) throw Malformed();
        for (std::size_t i = 0; i < others; ++i) source.others.push_back(extent());
        source.frameRate = in.rational();
        source.width = in.get<std::int32_t>();
        source.height = in.get<std::int32_t>();
        source.still = in.flag();
        source.skippedStreams = in.get<std::int32_t>();
        in.finish();
        if (!source.video && !source.audio) throw Malformed();
        if (source.video && (source.width <= 0 || source.height <= 0)) throw Malformed();
        return source;
    } catch (const Malformed&) {
        return stopped(file);
    }
}

Result<RemoteVideo> RemoteVideo::open(MediaProcess& process, const std::filesystem::path& file, int stream,
                                      std::stop_token stop, const ReadLimits& limits, const Decoding& decoding) {
    RemoteVideo video(process, file, stream, limits, decoding.hardware);
    if (const auto error = video.connect(stop)) return *error;
    return video;
}

RemoteVideo::RemoteVideo(RemoteVideo&& other) noexcept
    : process_(std::exchange(other.process_, nullptr)), file_(std::move(other.file_)), stream_(other.stream_),
      limits_(other.limits_), hardware_(other.hardware_), generation_(other.generation_), id_(other.id_), size_(other.size_),
      width_(other.width_), height_(other.height_) {}

RemoteVideo::~RemoteVideo() {
    if (process_ && process_->service_ && generation_ == process_->generation_)
        (void)process_->ask(code(Request::Close), Writer().put(id_).body, file_, limits_.request, {});
}

std::optional<Error> RemoteVideo::connect(std::stop_token stop) {
    if (process_->service_ && generation_ == process_->generation_) return std::nullopt;
    generation_ = 0;
    const auto lent = process_->lend(file_, stop);
    if (!lent) return lent.error();
    Writer out;
    out.body = describe(file_, *lent, limits_);
    // The graphics driver is the first suspect.
    out.put(static_cast<std::int32_t>(stream_)).put<std::uint8_t>(hardware_ && process_->strikes(file_) == 0);
    const auto answer = process_->ask(code(Request::OpenVideo), out.body, file_, limits_.open, stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        id_ = in.get<std::uint64_t>();
        size_ = in.get<std::uint64_t>();
        width_ = in.get<std::int32_t>();
        height_ = in.get<std::int32_t>();
        in.finish();
        if (width_ <= 0 || height_ <= 0) throw Malformed();
    } catch (const Malformed&) {
        return process_->stopped(file_);
    }
    generation_ = process_->generation_;
    return std::nullopt;
}

Result<std::size_t> RemoteVideo::indexAt(const Rational& seconds, std::stop_token stop) {
    if (const auto error = connect(stop)) return *error;
    const auto answer = process_->ask(code(Request::FindPicture), Writer().put(id_).put(seconds).body, file_, limits_.request, stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        const bool found = in.flag();
        const auto index = in.get<std::uint64_t>();
        in.finish();
        if (!found) return Error::NoPicture;
        if (index >= size_) throw Malformed();
        return static_cast<std::size_t>(index);
    } catch (const Malformed&) {
        return process_->stopped(file_);
    }
}

Result<Image> RemoteVideo::read(std::size_t index, int width, int height, std::stop_token stop) {
    if (const auto error = connect(stop)) return *error;
    const auto body = Writer().put(id_).put(static_cast<std::uint64_t>(index)).put(static_cast<std::int32_t>(width))
                          .put(static_cast<std::int32_t>(height)).body;
    // The largest picture that fits. Its pixels come through the shared memory.
    const std::size_t largest = width > 0 && height > 0 ? std::size_t{4} * static_cast<std::size_t>(width) * static_cast<std::size_t>(height) : 0;
    if (largest == 0) return Error::InvalidArgument;
    const void* shared = process_->service_->shared(largest);
    if (!shared) return Error::LimitReached;
    const auto answer = process_->ask(code(Request::ReadImage), body, file_, limits_.request, stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        Image image{in.get<std::int32_t>(), in.get<std::int32_t>(), {}};
        if (image.width <= 0 || image.height <= 0 || image.width > width || image.height > height) throw Malformed();
        const auto pixels = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
        image.transparent = in.flag();
        in.finish();
        const auto* first = static_cast<const std::uint32_t*>(shared);
        image.pixels.assign(first, first + pixels);
        image.fullWidth = width_;
        image.fullHeight = height_;
        return image;
    } catch (const Malformed&) {
        return process_->stopped(file_);
    }
}

Result<RemoteAudio> RemoteAudio::open(MediaProcess& process, const std::filesystem::path& file, int stream,
                                      std::stop_token stop, const ReadLimits& limits) {
    RemoteAudio audio(process, file, stream, limits);
    if (const auto error = audio.connect(stop)) return *error;
    return audio;
}

RemoteAudio::RemoteAudio(RemoteAudio&& other) noexcept
    : process_(std::exchange(other.process_, nullptr)), file_(std::move(other.file_)), stream_(other.stream_),
      limits_(other.limits_), generation_(other.generation_), id_(other.id_), rate_(other.rate_),
      channels_(other.channels_), start_(other.start_), end_(other.end_) {}

RemoteAudio::~RemoteAudio() {
    if (process_ && process_->service_ && generation_ == process_->generation_)
        (void)process_->ask(code(Request::Close), Writer().put(id_).body, file_, limits_.request, {});
}

std::optional<Error> RemoteAudio::connect(std::stop_token stop) {
    if (process_->service_ && generation_ == process_->generation_) return std::nullopt;
    const bool again = std::exchange(generation_, 0) != 0;
    const auto lent = process_->lend(file_, stop);
    if (!lent) return lent.error();
    const auto body = describe(file_, *lent, limits_) + Writer().put(static_cast<std::int32_t>(stream_)).body;
    const auto answer = process_->ask(code(Request::OpenAudio), body, file_, limits_.open * 2, stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        const auto id = in.get<std::uint64_t>();
        const int rate = in.get<std::int32_t>(), channels = in.get<std::int32_t>();
        const auto start = in.get<std::int64_t>(), end = in.get<std::int64_t>();
        in.finish();
        if (rate <= 0 || channels <= 0 || channels > 64 || end <= start) throw Malformed();
        if (again && (rate != rate_ || channels != channels_ || start != start_ || end != end_))
            return Error::UnsupportedMedia; // another file has taken its place
        std::tie(id_, rate_, channels_, start_, end_) = std::tie(id, rate, channels, start, end);
    } catch (const Malformed&) {
        return process_->stopped(file_);
    }
    generation_ = process_->generation_;
    return std::nullopt;
}

Result<AudioBlock> RemoteAudio::read(std::int64_t first, int count, std::stop_token stop) {
    if (const auto error = connect(stop)) return *error;
    if (count <= 0) return Error::InvalidArgument;
    const auto body = Writer().put(id_).put(first).put(static_cast<std::int32_t>(count)).body;
    const auto answer = process_->ask(code(Request::ReadSamples), body, file_, limits_.request, stop);
    if (!answer) return answer.error();
    try {
        Reader in(*answer);
        AudioBlock block;
        block.first = first;
        block.channels = channels_;
        block.damaged = in.flag();
        const auto values = static_cast<std::size_t>(count) * static_cast<std::size_t>(channels_);
        if (answer->size() != 1 + values * sizeof(float)) throw Malformed();
        block.samples.resize(values);
        in.copy(block.samples.data(), values * sizeof(float));
        return block;
    } catch (const Malformed&) {
        return process_->stopped(file_);
    }
}

} // namespace librestory
