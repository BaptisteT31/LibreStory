// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <chrono>
#include <stdexcept>
#include <vector>
#include <algorithm>
#include <string>
#include <cmath>
#include <cstdint>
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

// Restart keeps the original trial policy for matched comparisons only.
enum class Recovery { Restart, Bounded };
struct SeekLimits {
    int attempts=4;             // container seeks per request
    int frames=1200;            // decoded pictures per request
    double milliseconds=5000;   // checked between packets and pictures
};
struct SeekError : std::runtime_error {
    enum Kind { Range, Anchor, Attempts, Frames, Time, End, Timestamp, Cancelled } kind;
    SeekError(Kind k,const char* message) : std::runtime_error(message),kind(k) {}
};

// One owner per stream. Frames are addressed by presentation order. The default
// path accepts zero-origin 30 fps CFR. Other sources need indexed timestamps.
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
    Recovery recovery=Recovery::Bounded;
    SeekLimits limits;
    // Drop non-reference pictures that precede the target. The codec never needs
    // them, so a seek inside a long GOP submits less work.
    bool skipDisposable=false;
    int packets=0;
    std::vector<int64_t> times; // Empty for the exact CFR contract.
    std::function<void(const TraceEvent&)> trace;
    std::function<bool()> cancelled;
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
    void open(const char* path, AVBufferRef* device = nullptr, int threads = 4, bool indexed = false) {
        if (!frame || !packet) throw std::bad_alloc();
        check(avformat_open_input(&file, path, nullptr, nullptr));
        check(avformat_find_stream_info(file, nullptr));
        const AVCodec* decoder = nullptr;
        stream = av_find_best_stream(file, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
        check(stream);
        codec = avcodec_alloc_context3(decoder);
        if (!codec) throw std::bad_alloc();
        auto* track = file->streams[stream];
        if (indexed) indexTimes();
        else {
            require(!av_cmp_q(av_guess_frame_rate(file, track, nullptr), {30,1})
                    && track->start_time == 0, "Invalid source clock");
            count=int(track->nb_frames);
            require(count>0,"Unknown frame count");
        }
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
    int64_t target(int index) const {
        return times.empty() ? av_rescale_q(index, {1,30}, file->streams[stream]->time_base)
                             : times.at(size_t(index));
    }
    AVFrame* at(int index) {
        if (index<0 || index>=count) throw SeekError(SeekError::Range,"Source range");
        if (index == last) return frame;
        return recovery==Recovery::Restart ? restartAt(index) : boundedAt(index);
    }

    // Exchange the open stream and its position. Hooks and limits stay put.
    void exchange(Decoder& o) {
        std::swap(file,o.file); std::swap(codec,o.codec);
        std::swap(frame,o.frame); std::swap(packet,o.packet);
        std::swap(stream,o.stream); std::swap(last,o.last); std::swap(count,o.count);
        std::swap(times,o.times); std::swap(keys,o.keys); std::swap(dirty,o.dirty);
    }

private:
    // A failed or cancelled request leaves unknown codec state. Seek next time.
    bool dirty=false;

    // Keyframes seen by the packet index, in presentation order.
    struct Key { int64_t pts,dts; };
    std::vector<Key> keys;

    // Demux once without decoding. Presentation order comes from packet PTS.
    void indexTimes() {
        for (;;) {
            int read=av_read_frame(file,packet);
            if (read==AVERROR_EOF) break;
            check(read);
            // Edit lists mark decode-only pictures. They never reach the output.
            bool video=packet->stream_index==stream,shown=!(packet->flags&AV_PKT_FLAG_DISCARD);
            bool key=packet->flags&AV_PKT_FLAG_KEY;
            auto pts=packet->pts,dts=packet->dts;
            av_packet_unref(packet);
            if (!video) continue;
            if (dts==AV_NOPTS_VALUE) dts=pts; // Matroska stores no DTS.
            if (pts==AV_NOPTS_VALUE)
                throw SeekError(SeekError::Timestamp,"Source has packets without timestamps");
            if (key) keys.push_back({pts,dts});
            if (shown) times.push_back(pts);
        }
        std::sort(times.begin(),times.end());
        std::sort(keys.begin(),keys.end(),[](Key a,Key b){return a.pts<b.pts;});
        if (std::adjacent_find(times.begin(),times.end())!=times.end())
            throw SeekError(SeekError::Timestamp,"Source has duplicate timestamps");
        require(!times.empty(),"Empty video stream");
        count=int(times.size());
        dirty=true;
    }

    // Seek, flush, then discard pictures the codec had already queued. FFmpeg
    // 9.1 HEVC can return them after a flush when it runs with one thread.
    void reposition(int64_t anchor) {
        note("seek",anchor);
        if (av_seek_frame(file,stream,anchor,AVSEEK_FLAG_BACKWARD)<0)
            throw SeekError(SeekError::Anchor,"No random access point before target");
        avcodec_flush_buffers(codec);
        ++seeks;
        for (;;) {
            int got=avcodec_receive_frame(codec,frame);
            if (got==AVERROR(EAGAIN)) return;
            check(got);
            ++stale;
            note("stale",frame->best_effort_timestamp);
        }
    }

    AVFrame* boundedAt(int index) {
        const auto pts=target(index);
        note("request",pts,last);
        const auto started=Clock::now();
        const int before=decoded;
        bool seekNow=dirty || index<last || index>last+32;
        last=-1;
        dirty=true;
        int attempts=0;
        int64_t anchor=pts,earliest=INT64_MAX;
        // With an index, name the exact keyframe. Containers without their own
        // index can land anywhere before it, so skip forward or back off.
        auto next=std::upper_bound(keys.begin(),keys.end(),pts,[](int64_t t,Key k){return t<k.pts;});
        const Key* want=nullptr;
        int64_t backoff=std::max<int64_t>(1,av_rescale_q(1,{1,1},file->streams[stream]->time_base));
        auto choose=[&] {
            if (next==keys.begin()) throw SeekError(SeekError::Anchor,"No earlier random access point");
            want=&*--next;
            anchor=std::min(want->pts,want->dts);
        };
        if (seekNow && !keys.empty()) choose();
        for (;;) {
            bool landing=false,precededTarget=!seekNow;
            if (seekNow) {
                if (++attempts>limits.attempts)
                    throw SeekError(SeekError::Attempts,"Seek attempts exhausted");
                if (attempts>1) ++retries;
                reposition(anchor);
                landing=true;
            }
            seekNow=true;
            for (;;) {
                if (cancelled && cancelled()) throw SeekError(SeekError::Cancelled,"Request superseded");
                if (ms(started)>limits.milliseconds) throw SeekError(SeekError::Time,"Seek time limit");
                if (decoded-before>=limits.frames) throw SeekError(SeekError::Frames,"Seek frame limit");
                int got=landing ? AVERROR(EAGAIN) : avcodec_receive_frame(codec,frame);
                if (got==AVERROR_EOF) throw SeekError(SeekError::End,"Stream ended before target");
                if (got==AVERROR(EAGAIN)) {
                    int read=av_read_frame(file,packet);
                    if (read==AVERROR_EOF && landing) {
                        if (!want) throw SeekError(SeekError::Anchor,"No random access point after seek");
                        anchor=std::min(want->pts,want->dts)-backoff;
                        backoff*=2;
                        break;
                    }
                    if (read==AVERROR_EOF) {
                        check(avcodec_send_packet(codec,nullptr));
                        continue;
                    }
                    check(read);
                    if (packet->stream_index!=stream) { av_packet_unref(packet); continue; }
                    bool key=packet->flags&AV_PKT_FLAG_KEY;
                    auto at=packet->pts,dts=packet->dts;
                    note("packet",at,dts,key);
                    if (landing && want) {
                        if (!key || at!=want->pts) {
                            av_packet_unref(packet);
                            if (dts==AV_NOPTS_VALUE || dts<want->dts) continue;
                            anchor=std::min(want->pts,want->dts)-backoff;
                            backoff*=2;
                            break;
                        }
                        landing=false;
                    } else if (landing) {
                        // Some indices are ordered by DTS, so an open-GOP anchor
                        // can present after its own leading pictures.
                        bool late=at==AV_NOPTS_VALUE || at>pts;
                        if (!key || late) {
                            av_packet_unref(packet);
                            auto place=dts==AV_NOPTS_VALUE ? at : at==AV_NOPTS_VALUE ? dts : std::min(at,dts);
                            if (place==AV_NOPTS_VALUE) throw SeekError(SeekError::Timestamp,"Anchor lacks timestamps");
                            anchor=stepBack(place,earliest);
                            break;
                        }
                        anchor=std::min(at,dts==AV_NOPTS_VALUE ? at : dts);
                        landing=false;
                    }
                    codec->skip_frame=skipDisposable && at!=AV_NOPTS_VALUE && at<pts ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
                    ++packets;
                    int sent=avcodec_send_packet(codec,packet);
                    av_packet_unref(packet);
                    check(sent);
                    continue;
                }
                check(got);
                ++decoded;
                auto actual=frame->best_effort_timestamp;
                if (actual==AV_NOPTS_VALUE) throw SeekError(SeekError::Timestamp,"Missing frame timestamp");
                note("output",actual);
                if (actual==pts) {
                    last=index;
                    dirty=false;
                    note("return",pts,decoded-before);
                    return frame;
                }
                if (actual>pts) {
                    // Continuous output on both sides proves the target absent.
                    if (precededTarget) throw SeekError(SeekError::Timestamp,"No picture at target timestamp");
                    if (keys.empty()) anchor=stepBack(anchor,earliest);
                    else choose();
                    break;
                }
                precededTarget=true;
            }
        }
    }

    static int64_t stepBack(int64_t place,int64_t& earliest) {
        if (place>=earliest) throw SeekError(SeekError::Anchor,"No earlier random access point");
        earliest=place;
        return place-1;
    }

    AVFrame* restartAt(int index) {
        const auto pts=target(index);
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
        if (dirty || index < last || index > last + 32) seek(pts);
        last = -1;
        dirty=true;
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
                // Historical behavior, retained as the comparison baseline. It
                // mistakes a stale queued picture for a late container seek.
                require(!retried,"Missed target after replay from start");
                fprintf(stderr,"PTS overshoot: wanted %lld got %lld, replaying\n",
                        (long long)pts,(long long)actual);
                ++retries;
                retried=true;
                seek(0);
                continue;
            }
            if (actual == pts) {
                last = index;
                dirty=false;
                note("return",pts,decoded-before);
                return frame;
            }
        }
    }
};
