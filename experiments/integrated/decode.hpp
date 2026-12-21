// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <chrono>
#include <stdexcept>
#include <vector>
#include <algorithm>
#include <string>
#include <cmath>
#include <functional>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}

using Clock = std::chrono::steady_clock;
inline double ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now()-start).count();
}
inline double percentile(std::vector<double> values, double p) {
    if (values.empty()) return -1;
    std::sort(values.begin(),values.end());
    return values.at(size_t(std::ceil(values.size()*p))-1);
}
inline void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
inline void check(int status) {
    if (status < 0) {
        char err[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(status, err, sizeof(err));
        throw std::runtime_error(err);
    }
}

// Optional observer for seek diagnostics. Timestamps use the stream time base.
// request/return: a=target, b=previous target or decoded count.
// seek: a=anchor. packet: a=pts, b=dts, key. output: a=pts, b=packets since flush.
struct TraceEvent {
    const char* name;
    int64_t a=0,b=0;
    bool key=false;
};

// One owner per stream. Only the generated 30 fps CFR sources are supported.
struct Decoder {
    AVFormatContext* file = nullptr;
    AVCodecContext* codec = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    int stream = -1, last = -1;
    int seeks=0, decoded=0, retries=0;
    // Frames returned after a flush before any new packet was submitted.
    int stale=0;
    int count=0;
    std::function<void(const TraceEvent&)> trace;
    void note(const char* name,int64_t a=0,int64_t b=0,bool key=false) const {
        if (trace) trace({name,a,b,key});
    }
    Decoder() = default;
    Decoder(const Decoder&) = delete;
    ~Decoder() {
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        avformat_close_input(&file);
    }
    void open(const char* path, AVBufferRef* device = nullptr, int threads = 4) {
        if (!frame || !packet) throw std::bad_alloc();
        check(avformat_open_input(&file, path, nullptr, nullptr));
        check(avformat_find_stream_info(file, nullptr));
        const AVCodec* decoder = nullptr;
        stream = av_find_best_stream(file, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
        check(stream);
        codec = avcodec_alloc_context3(decoder);
        if (!codec) throw std::bad_alloc();
        auto* track = file->streams[stream];
        require(!av_cmp_q(av_guess_frame_rate(file, track, nullptr), {30,1})
                && track->start_time == 0, "Invalid source clock");
        count=int(track->nb_frames);
        require(count>0,"Unknown frame count");
        check(avcodec_parameters_to_context(codec, track->codecpar));
        codec->thread_count = device ? 1 : threads;
        if (device) {
            codec->hw_device_ctx = av_buffer_ref(device);
            if (!codec->hw_device_ctx) throw std::bad_alloc();
            codec->get_format = [](AVCodecContext*, const AVPixelFormat* choices) {
                for (; *choices != AV_PIX_FMT_NONE; ++choices)
                    if (*choices == AV_PIX_FMT_D3D11) return *choices;
                return AV_PIX_FMT_NONE;
            };
        }
        check(avcodec_open2(codec, decoder, nullptr));
    }
    AVFrame* at(int index) {
        require(index >= 0 && index < count, "Source range");
        if (index == last) return frame;
        auto pts = av_rescale_q(index, {1,30}, file->streams[stream]->time_base);
        note("request",pts,last);
        const int before=decoded;
        int packets=-1; // Negative while continuing without a flush.
        auto seek=[&](int64_t anchor) {
            note("seek",anchor);
            check(av_seek_frame(file,stream,anchor,AVSEEK_FLAG_BACKWARD));
            avcodec_flush_buffers(codec);
            ++seeks;
            packets=0;
        };
        bool retried=false;
        if (index < last || index > last + 32) seek(pts);
        last = -1;
        for (;;) {
            int got = avcodec_receive_frame(codec, frame);
            if (got == AVERROR(EAGAIN)) {
                int read = av_read_frame(file, packet);
                if (read == AVERROR_EOF) {
                    check(avcodec_send_packet(codec, nullptr));
                    continue;
                }
                check(read);
                bool video=packet->stream_index==stream;
                if (video) note("packet",packet->pts,packet->dts,packet->flags&AV_PKT_FLAG_KEY);
                int sent = video ? avcodec_send_packet(codec, packet) : 0;
                if (video && packets>=0) ++packets;
                av_packet_unref(packet);
                check(sent);
                continue;
            }
            check(got);
            ++decoded;
            auto actual=frame->best_effort_timestamp;
            require(actual!=AV_NOPTS_VALUE,"Missing frame timestamp");
            note("output",actual,packets);
            stale+=packets==0;
            if (actual>pts) {
                // With one HEVC thread, FFmpeg 9.1 can return a picture queued
                // before avcodec_flush_buffers. Its timestamp then looks like a
                // late seek. Retry once from the known zero origin.
                require(!retried,"Missed target after replay from start");
                fprintf(stderr,"PTS overshoot: wanted %lld got %lld, replaying\n",
                        (long long)pts,(long long)actual);
                ++retries;
                retried=true;
                seek(0);
                continue;
            }
            if (frame->best_effort_timestamp == pts) {
                last = index;
                note("return",pts,decoded-before);
                return frame;
            }
        }
    }
};
