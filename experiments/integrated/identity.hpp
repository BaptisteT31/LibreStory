// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "decode.hpp"
#include <array>
#include <map>
#include <memory>
#include <set>
extern "C" {
#include <libavutil/mem.h>
#include <libavutil/murmur3.h>
#include <libavutil/pixdesc.h>
}

// Image identity independent of the decoder under test. Software planar frames
// and D3D11VA readbacks reduce to the same visible samples before hashing.
using Digest=std::array<uint8_t,16>;

template<class T>
void hashPlanes(AVMurMur3* state,const AVFrame* f,int shift) {
    const bool packed=f->format==AV_PIX_FMT_P010LE || f->format==AV_PIX_FMT_NV12;
    std::vector<T> line(static_cast<size_t>(f->width));
    for (int plane=0;plane<3;++plane) {
        const int w=plane ? (f->width+1)/2 : f->width,h=plane ? (f->height+1)/2 : f->height;
        const int source=packed && plane ? 1 : plane;
        const int step=packed && plane ? 2 : 1,offset=packed && plane==2 ? 1 : 0;
        for (int y=0;y<h;++y) {
            auto* row=reinterpret_cast<const T*>(f->data[source]+ptrdiff_t(y)*f->linesize[source]);
            for (int x=0;x<w;++x) line[size_t(x)]=T(row[x*step+offset]>>shift);
            av_murmur3_update(state,reinterpret_cast<const uint8_t*>(line.data()),size_t(w)*sizeof(T));
        }
    }
}

inline Digest digest(const AVFrame* frame) {
    std::unique_ptr<AVFrame,void(*)(AVFrame*)> local(nullptr,[](AVFrame* f){av_frame_free(&f);});
    if (frame->format==AV_PIX_FMT_D3D11) {
        local.reset(av_frame_alloc());
        if (!local) throw std::bad_alloc();
        check(av_hwframe_transfer_data(local.get(),frame,0));
        local->width=frame->width;
        local->height=frame->height;
        frame=local.get();
    }
    std::unique_ptr<AVMurMur3,void(*)(void*)> state(av_murmur3_alloc(),av_free);
    if (!state) throw std::bad_alloc();
    av_murmur3_init(state.get());
    switch (frame->format) {
    case AV_PIX_FMT_YUV420P: case AV_PIX_FMT_NV12: hashPlanes<uint8_t>(state.get(),frame,0); break;
    case AV_PIX_FMT_YUV420P10LE: hashPlanes<uint16_t>(state.get(),frame,0); break;
    case AV_PIX_FMT_P010LE: hashPlanes<uint16_t>(state.get(),frame,6); break;
    default: throw std::runtime_error("Unsupported identity format");
    }
    Digest out{};
    av_murmur3_final(state.get(),out.data());
    return out;
}

// Decode the whole stream once in software. This reader never seeks or flushes
// and shares no control flow with Decoder.
struct SequentialMap {
    std::map<int64_t,Digest> images;
    std::vector<int64_t> times,keys;
    std::set<int64_t> leading; // Decoded after a keyframe but presented before it.
    AVRational base{};
    explicit SequentialMap(const char* path) {
        AVFormatContext* raw=nullptr;
        check(avformat_open_input(&raw,path,nullptr,nullptr));
        std::unique_ptr<AVFormatContext,void(*)(AVFormatContext*)> file(raw,[](AVFormatContext* f){avformat_close_input(&f);});
        check(avformat_find_stream_info(raw,nullptr));
        const AVCodec* decoder=nullptr;
        int stream=av_find_best_stream(raw,AVMEDIA_TYPE_VIDEO,-1,-1,&decoder,0);
        check(stream);
        base=raw->streams[stream]->time_base;
        std::unique_ptr<AVCodecContext,void(*)(AVCodecContext*)> codec(avcodec_alloc_context3(decoder),
                [](AVCodecContext* c){avcodec_free_context(&c);});
        std::unique_ptr<AVPacket,void(*)(AVPacket*)> packet(av_packet_alloc(),[](AVPacket* p){av_packet_free(&p);});
        std::unique_ptr<AVFrame,void(*)(AVFrame*)> frame(av_frame_alloc(),[](AVFrame* f){av_frame_free(&f);});
        if (!codec || !packet || !frame) throw std::bad_alloc();
        check(avcodec_parameters_to_context(codec.get(),raw->streams[stream]->codecpar));
        codec->thread_count=8;
        check(avcodec_open2(codec.get(),decoder,nullptr));
        std::set<Digest> unique;
        for (bool end=false;!end;) {
            int status=av_read_frame(raw,packet.get());
            if (status==AVERROR_EOF) {
                end=true;
                check(avcodec_send_packet(codec.get(),nullptr));
            } else {
                check(status);
                bool video=packet->stream_index==stream;
                if (video && packet->flags&AV_PKT_FLAG_KEY) keys.push_back(packet->pts);
                else if (video && !keys.empty() && packet->pts<keys.back()) leading.insert(packet->pts);
                if (video) check(avcodec_send_packet(codec.get(),packet.get()));
                av_packet_unref(packet.get());
                if (!video) continue;
            }
            while ((status=avcodec_receive_frame(codec.get(),frame.get()))>=0) {
                require(frame->pts!=AV_NOPTS_VALUE,"Reference frame lacks a timestamp");
                auto image=digest(frame.get());
                require(images.emplace(frame->pts,image).second,"Duplicate reference timestamp");
                require(unique.insert(image).second,"Fixture frames are not distinguishable");
                times.push_back(frame->pts);
            }
            if (status!=AVERROR(EAGAIN) && status!=AVERROR_EOF) check(status);
        }
        require(std::is_sorted(times.begin(),times.end()),"Reference not in presentation order");
    }
};
