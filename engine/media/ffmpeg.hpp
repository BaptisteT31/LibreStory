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
using Format = std::unique_ptr<AVFormatContext, Release<AVFormatContext, avformat_close_input>>;
using Codec = std::unique_ptr<AVCodecContext, Release<AVCodecContext, avcodec_free_context>>;
using Packet = std::unique_ptr<AVPacket, Release<AVPacket, av_packet_free>>;
using Frame = std::unique_ptr<AVFrame, Release<AVFrame, av_frame_free>>;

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
    static int interrupted(void* self) {
        const auto* guard = static_cast<const Guard*>(self);
        return guard->stop.stop_requested() || Clock::now() > guard->deadline;
    }
};

inline Rational rational(AVRational value, Rational fallback) {
    return value.num > 0 && value.den > 0 ? Rational{value.num, value.den} : fallback;
}

inline std::string text(const char* name) { return name ? name : "unknown"; }

inline Format openFile(const std::filesystem::path& path, Guard& guard) {
    av_log_set_level(AV_LOG_QUIET); // errors reach the caller as values
    std::error_code ignored;
    if (!std::filesystem::is_regular_file(path, ignored)) throw Failed{Error::NotFound};
    AVFormatContext* raw = avformat_alloc_context();
    if (!raw) throw std::bad_alloc();
    raw->interrupt_callback = {&Guard::interrupted, &guard};
    // Local files only, also for anything that a container refers to.
    AVDictionary* options = nullptr;
    av_dict_set(&options, "protocol_whitelist", "file", 0);
    const std::u8string name = path.u8string();
    const std::string url = "file:" + std::string(name.begin(), name.end());
    const int opened = avformat_open_input(&raw, url.c_str(), nullptr, &options); // frees raw on failure
    av_dict_free(&options);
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
