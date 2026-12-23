// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <map>

#include "core/runtime/service.hpp"
#include "engine/media/media.hpp"

namespace librestory {

// Reads media in another process, so that a decoder that crashes, hangs or uses
// too much memory cannot take the editor with it. The process has no access to
// files, so this side opens each one for it. The process starts when it is
// needed, and again after it stopped. Used by one thread at a time.
//
// A file that stopped the process is tried once more without the GPU, and then
// refused until forgive().
class MediaProcess {
public:
    explicit MediaProcess(Services start) : start_(std::move(start)) {}

    Result<MediaSource> inspect(const std::filesystem::path&, std::stop_token = {}, const ReadLimits& = {});
    // Ends the process, which closes all files.
    void close() { service_.reset(); }
    void forgive() { strikes_.clear(); }
    // Times that the process stopped or had to be stopped.
    int failures() const { return failures_; }

private:
    friend class RemoteVideo;
    friend class RemoteAudio;
    static constexpr std::chrono::milliseconds grace{3000}; // to react before it is stopped
    Result<std::string> ask(std::uint32_t kind, const std::string& body, const std::filesystem::path& file,
                            std::chrono::milliseconds limit, std::stop_token);
    std::optional<Error> start(const std::filesystem::path& file);
    Result<std::uint64_t> lend(const std::filesystem::path& file, std::stop_token);
    Error stopped(const std::filesystem::path& file);
    int strikes(const std::filesystem::path& file) const {
        const auto found = strikes_.find(file);
        return found == strikes_.end() ? 0 : found->second;
    }

    Services start_;
    std::unique_ptr<Service> service_;
    std::uint64_t generation_ = 0; // of the running process
    std::uint64_t number_ = 0;
    int failures_ = 0;
    std::map<std::filesystem::path, int> strikes_;
};

// Like VideoReader with toImage(). Opens its file again in a new process. The
// media process must outlive it.
class RemoteVideo {
public:
    static Result<RemoteVideo> open(MediaProcess&, const std::filesystem::path&, int stream, std::stop_token = {},
                                    const ReadLimits& = {}, const Decoding& = {});
    RemoteVideo(RemoteVideo&&) noexcept;
    RemoteVideo& operator=(RemoteVideo&&) = delete;
    ~RemoteVideo();

    // NoPicture outside the range.
    Result<std::size_t> indexAt(const Rational& seconds, std::stop_token = {});
    Result<Image> read(std::size_t index, int maximumWidth, int maximumHeight, std::stop_token = {});

private:
    RemoteVideo(MediaProcess& process, std::filesystem::path file, int stream, const ReadLimits& limits, bool hardware)
        : process_(&process), file_(std::move(file)), stream_(stream), limits_(limits), hardware_(hardware) {}
    std::optional<Error> connect(std::stop_token);

    MediaProcess* process_;
    std::filesystem::path file_;
    int stream_;
    ReadLimits limits_;
    bool hardware_;
    std::uint64_t generation_ = 0;
    std::uint64_t id_ = 0;
    std::uint64_t size_ = 0;
    int width_ = 0, height_ = 0; // for display
};

// Like AudioReader.
class RemoteAudio {
public:
    static Result<RemoteAudio> open(MediaProcess&, const std::filesystem::path&, int stream, std::stop_token = {},
                                    const ReadLimits& = {});
    RemoteAudio(RemoteAudio&&) noexcept;
    RemoteAudio& operator=(RemoteAudio&&) = delete;
    ~RemoteAudio();

    int rate() const { return rate_; }
    int channels() const { return channels_; }
    std::int64_t start() const { return start_; }
    std::int64_t end() const { return end_; }
    Result<AudioBlock> read(std::int64_t first, int count, std::stop_token = {});

private:
    RemoteAudio(MediaProcess& process, std::filesystem::path file, int stream, const ReadLimits& limits)
        : process_(&process), file_(std::move(file)), stream_(stream), limits_(limits) {}
    std::optional<Error> connect(std::stop_token);

    MediaProcess* process_;
    std::filesystem::path file_;
    int stream_;
    ReadLimits limits_;
    std::uint64_t generation_ = 0;
    std::uint64_t id_ = 0;
    int rate_ = 0;
    int channels_ = 0;
    std::int64_t start_ = 0;
    std::int64_t end_ = 0;
};

} // namespace librestory
