// SPDX-License-Identifier: GPL-3.0-only
// Seek a persistent libav decoder to exact CFR frame boundaries.
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <memory>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/sha.h>
}

static void check(int status) {
    if (status < 0) {
        char err[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(status, err, sizeof(err));
        throw std::runtime_error(err);
    }
}

struct Decoder {
    AVFormatContext* file = nullptr;
    AVCodecContext* codec = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    AVSHA* hash = av_sha_alloc();
    int stream = -1;
    AVRational rate{};
    Decoder() = default;
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    ~Decoder() {
        av_free(hash);
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        avformat_close_input(&file);
    }

    void open(const char* path, int threads) {
        if (!frame || !packet || !hash) throw std::bad_alloc();
        check(avformat_open_input(&file, path, nullptr, nullptr));
        check(avformat_find_stream_info(file, nullptr));
        const AVCodec* decoder = nullptr;
        stream = av_find_best_stream(file, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
        check(stream);
        codec = avcodec_alloc_context3(decoder);
        if (!codec) throw std::bad_alloc();
        auto* track = file->streams[stream];
        rate = av_guess_frame_rate(file, track, nullptr);
        if (rate.num <= 0 || rate.den <= 0 || track->start_time != 0)
            throw std::runtime_error("Expected a zero-origin CFR fixture");
        check(avcodec_parameters_to_context(codec, track->codecpar));
        codec->thread_count = threads;
        check(avcodec_open2(codec, decoder, nullptr));
    }

    int seek(int index) {
        const auto pts = av_rescale_q(index, av_inv_q(rate), file->streams[stream]->time_base);
        check(av_seek_frame(file, stream, pts, AVSEEK_FLAG_BACKWARD));
        avcodec_flush_buffers(codec);
        int decoded = 0;
        for (;;) {
            int read = av_read_frame(file, packet);
            if (read == AVERROR_EOF) {
                check(avcodec_send_packet(codec, nullptr));
            } else {
                check(read);
                if (packet->stream_index != stream) {
                    av_packet_unref(packet);
                    continue;
                }
                int sent = avcodec_send_packet(codec, packet);
                av_packet_unref(packet);
                check(sent);
            }
            for (;;) {
                int got = avcodec_receive_frame(codec, frame);
                if (got == AVERROR(EAGAIN)) break;
                check(got);
                ++decoded;
                if (frame->best_effort_timestamp == pts) return decoded;
                if (frame->best_effort_timestamp > pts) throw std::runtime_error("Missed target PTS");
                av_frame_unref(frame);
            }
            if (read == AVERROR_EOF) throw std::runtime_error("No target frame");
        }
    }

    void fingerprint() {
        if (frame->format != AV_PIX_FMT_YUV420P) throw std::runtime_error("Expected 8-bit 4:2:0");
        check(av_sha_init(hash, 256));
        for (int i=0; i<frame->height; ++i)
            av_sha_update(hash, frame->data[0] + i*frame->linesize[0], frame->width);
        std::array<unsigned char, 32> bytes{};
        av_sha_final(hash, bytes.data());
        for (auto v: bytes) std::printf("%02x", unsigned(v));
        std::printf("\n");
        av_frame_unref(frame);
    }
};

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    Decoder decoder;
    decoder.open(argv[1], std::atoi(argv[2]));
    using Clock = std::chrono::steady_clock;
    for (int i=0; i<205; ++i) {
        int position = (i * 73 + 17) % 180;
        auto start = Clock::now();
        int decoded = decoder.seek(position);
        double ms = std::chrono::duration<double, std::milli>(Clock::now()-start).count();
        std::printf("%d,%d,%.5f,",position,decoded,ms);
        decoder.fingerprint();
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
