// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Shared by the source files of the engine. Nothing else may include it.
#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>

#include "core/time/time.hpp"
#include "engine/media/media.hpp"

// The headers of FFmpeg do not pass the warnings of this project.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wpedantic"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#pragma GCC diagnostic pop

namespace librestory::media {

using Clock = std::chrono::steady_clock;

// Thrown inside the engine only. The public functions convert it to a Result.
struct Failed { Error error; };

template <class T, void (*release)(T**)>
struct Release {
    void operator()(T* value) const { release(&value); }
};

// Lets FFmpeg abandon a slow read, and says why.
struct Guard {
    std::stop_token stop;
    Clock::time_point deadline = Clock::time_point::max();

    void begin(std::stop_token token, std::chrono::milliseconds limit) {
        stop = std::move(token);
        deadline = Clock::now() + limit;
    }
    void check() const {
        if (stop.stop_requested()) throw Failed{Error::Cancelled};
        if (Clock::now() > deadline) throw Failed{Error::LimitReached};
    }
    bool interrupted() const { return stop.stop_requested() || Clock::now() > deadline; }
    static int interrupted(void* self) { return static_cast<const Guard*>(self)->interrupted(); }
};

// Reads bytes that are already open for one format context.
struct Input {
    std::shared_ptr<ByteSource> bytes;
    const Guard* guard;
    std::int64_t position = 0;

    static int read(void* self, std::uint8_t* data, int size) {
        auto* input = static_cast<Input*>(self);
        if (input->guard->interrupted()) return AVERROR_EXIT;
        const int done = input->bytes->read(input->position, data, size);
        if (done > 0) input->position += done;
        return done > 0 ? done : done == 0 ? AVERROR_EOF : AVERROR(EIO);
    }
    static std::int64_t seek(void* self, std::int64_t offset, int origin) {
        auto* input = static_cast<Input*>(self);
        const std::int64_t size = input->bytes->size();
        origin &= ~AVSEEK_FORCE;
        if (origin == AVSEEK_SIZE) return size < 0 ? AVERROR(ENOSYS) : size;
        const std::int64_t from = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? input->position : size;
        std::int64_t target = 0;
        if (from < 0 || __builtin_add_overflow(from, offset, &target) || target < 0) return AVERROR(EINVAL);
        return input->position = target;
    }
};
struct CloseInput {
    void operator()(AVIOContext* io) const {
        delete static_cast<Input*>(io->opaque);
        av_freep(&io->buffer);
        avio_context_free(&io);
    }
};
using InputIo = std::unique_ptr<AVIOContext, CloseInput>;
struct CloseFormat {
    void operator()(AVFormatContext* file) const {
        const InputIo own(file->flags & AVFMT_FLAG_CUSTOM_IO ? file->pb : nullptr); // FFmpeg leaves it open
        avformat_close_input(&file);
    }
};
using Format = std::unique_ptr<AVFormatContext, CloseFormat>;
using Codec = std::unique_ptr<AVCodecContext, Release<AVCodecContext, avcodec_free_context>>;
using Packet = std::unique_ptr<AVPacket, Release<AVPacket, av_packet_free>>;
using Frame = std::unique_ptr<AVFrame, Release<AVFrame, av_frame_free>>;

inline Rational rational(AVRational value, Rational fallback) {
    return value.num > 0 && value.den > 0 ? Rational{value.num, value.den} : fallback;
}

inline std::string text(const char* name) { return name ? name : "unknown"; }

// Jumps to the last keyframe before a time. A read that was cancelled leaves its
// error in the context, and FFmpeg would report it again at the end of the file.
inline bool jump(AVFormatContext& file, int stream, std::int64_t to) {
    if (file.pb) file.pb->error = file.pb->eof_reached = 0;
    return av_seek_frame(&file, stream, to, AVSEEK_FLAG_BACKWARD) >= 0;
}

inline InputIo openBytes(const std::shared_ptr<ByteSource>& bytes, const Guard& guard) {
    constexpr int size = 1 << 16;
    auto input = std::make_unique<Input>(Input{bytes, &guard});
    auto* buffer = static_cast<unsigned char*>(av_malloc(size));
    AVIOContext* io = buffer ? avio_alloc_context(buffer, size, 0, input.get(), Input::read, nullptr, Input::seek) : nullptr;
    if (!io) {
        av_free(buffer);
        throw std::bad_alloc();
    }
    (void)input.release(); // now part of the context
    return InputIo(io);
}

inline Format openFile(const MediaFile& media, Guard& guard) {
    av_log_set_level(AV_LOG_QUIET); // errors reach the caller as values
    std::error_code ignored;
    if (!media.bytes && !std::filesystem::is_regular_file(media.path, ignored)) throw Failed{Error::NotFound};
    InputIo io = media.bytes ? openBytes(media.bytes, guard) : nullptr;
    AVFormatContext* raw = avformat_alloc_context();
    if (!raw) throw std::bad_alloc();
    raw->interrupt_callback = {&Guard::interrupted, &guard};
    raw->pb = io.get();
    // Local files only, also for anything that a container refers to.
    AVDictionary* options = nullptr;
    av_dict_set(&options, "protocol_whitelist", "file", 0);
    const std::u8string name = media.path.u8string();
    const std::string url = "file:" + std::string(name.begin(), name.end());
    const int opened = avformat_open_input(&raw, url.c_str(), nullptr, &options); // frees raw on failure
    av_dict_free(&options);
    if (raw) (void)io.release(); // closed with the file
    Format file(raw); // before anything can throw, or a cancelled open keeps the file
    guard.check();
    if (opened < 0) throw Failed{Error::UnsupportedMedia};
    const int analyzed = avformat_find_stream_info(file.get(), nullptr);
    guard.check();
    if (analyzed < 0) throw Failed{Error::UnsupportedMedia};
    return file;
}

// Runs a body that may throw and returns its value or a typed error.
template <class Body>
auto guarded(Body&& body) -> Result<decltype(body())> {
    try {
        return body();
    } catch (const Failed& failed) {
        return failed.error;
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
}

} // namespace librestory::media
