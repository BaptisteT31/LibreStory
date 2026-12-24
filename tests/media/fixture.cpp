// SPDX-License-Identifier: GPL-3.0-only
#include "tests/media/fixture.hpp"

#include <algorithm>
#include <cstring>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wpedantic"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
}
#pragma GCC diagnostic pop

#include "tests/check.hpp"

namespace {

// Two rows of eight blocks of 32 by 32 pixels, starting at (32, 32).
void draw(AVFrame& frame, int value, const Fixture& fixture) {
    for (int y = 0; y < frame.height; ++y)
        std::memset(frame.data[0] + y * frame.linesize[0], 128, static_cast<std::size_t>(frame.width));
    for (int plane : {1, 2})
        for (int y = 0; y < frame.height / 2; ++y)
            for (int x = 0; x < frame.width / 2; ++x)
                frame.data[plane][y * frame.linesize[plane] + x] =
                    static_cast<std::uint8_t>(plane == 1 ? fixture.blue + x % 24 * fixture.ramp : fixture.red + y % 24 * fixture.ramp);
    for (int bit = 0; bit < 16; ++bit)
        for (int y = 0; y < 32; ++y)
            std::memset(frame.data[0] + (32 + bit / 8 * 64 + y) * frame.linesize[0] + 32 + bit % 8 * 32,
                        value >> bit & 1 ? 235 : 16, 32);
}

} // namespace

int number(const std::uint8_t* plane, int stride, int bytes, int maximum) {
    int value = 0;
    for (int bit = 0; bit < 16; ++bit) {
        const std::uint8_t* at = plane + (32 + bit / 8 * 64 + 16) * stride + (32 + bit % 8 * 32 + 16) * bytes;
        const int level = bytes == 1 ? *at : at[0] | at[1] << 8;
        if (level > maximum * 3 / 4) value |= 1 << bit;
        else if (level > maximum / 4) return -1; // neither black nor white
    }
    return value;
}

void write(const std::filesystem::path& path, const Fixture& fixture) {
    const std::string name = path.string();
    AVFormatContext* file = nullptr;
    CHECK(avformat_alloc_output_context2(&file, nullptr, nullptr, name.c_str()) >= 0);
    const AVCodec* encoder = avcodec_find_encoder_by_name(fixture.codec.c_str());
    CHECK(encoder);
    AVCodecContext* codec = avcodec_alloc_context3(encoder);
    codec->width = fixtureWidth;
    codec->height = fixtureHeight;
    codec->pix_fmt = AV_PIX_FMT_YUV420P;
    codec->time_base = {1, fixture.timeBase};
    codec->framerate = {30, 1};
    codec->colorspace = static_cast<AVColorSpace>(fixture.matrix);
    codec->color_range = fixture.fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_UNSPECIFIED;
    codec->chroma_sample_location = static_cast<AVChromaLocation>(fixture.place);
    codec->sample_aspect_ratio = {fixture.pixelWidth, 1};
    codec->gop_size = fixture.gop;
    codec->max_b_frames = fixture.bFrames;
    codec->bit_rate = 2'000'000;
    codec->thread_count = 1;
    if (file->oformat->flags & AVFMT_GLOBALHEADER) codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    CHECK(avcodec_open2(codec, encoder, nullptr) >= 0);
    AVStream* stream = avformat_new_stream(file, nullptr);
    stream->time_base = codec->time_base;
    CHECK(avcodec_parameters_from_context(stream->codecpar, codec) >= 0);
    if (fixture.rotation) {
        auto* data = av_packet_side_data_new(&stream->codecpar->coded_side_data, &stream->codecpar->nb_coded_side_data,
                                             AV_PKT_DATA_DISPLAYMATRIX, 9 * sizeof(std::int32_t), 0);
        CHECK(data);
        av_display_rotation_set(reinterpret_cast<std::int32_t*>(data->data), fixture.rotation); // clockwise, unlike the getter
    }
    CHECK(avio_open(&file->pb, name.c_str(), AVIO_FLAG_WRITE) >= 0);
    CHECK(avformat_write_header(file, nullptr) >= 0);
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    for (std::size_t i = 0; i <= fixture.times.size(); ++i) {
        const bool more = i < fixture.times.size();
        if (more) {
            frame->format = codec->pix_fmt;
            frame->colorspace = codec->colorspace;
            frame->color_range = codec->color_range;
            frame->chroma_location = codec->chroma_sample_location;
            frame->width = codec->width;
            frame->height = codec->height;
            CHECK(av_frame_get_buffer(frame, 0) >= 0);
            draw(*frame, static_cast<int>(i), fixture);
            frame->pts = fixture.times[i];
        }
        CHECK(avcodec_send_frame(codec, more ? frame : nullptr) >= 0);
        if (more) av_frame_unref(frame);
        while (avcodec_receive_packet(codec, packet) >= 0) {
            // Without a duration, the MP4 edit list would hide the last picture.
            const auto next = std::upper_bound(fixture.times.begin(), fixture.times.end(), packet->pts);
            packet->duration = next != fixture.times.end() ? *next - packet->pts : fixture.times[1] - fixture.times[0];
            if (fixture.silent >= 0 && packet->pts == fixture.times[static_cast<std::size_t>(fixture.silent)]) {
                // A picture header with vop_coded = 0: valid data without a picture.
                std::uint32_t bits = packet->flags & AV_PKT_FLAG_KEY ? 0 : 2; // coding type I or B
                bits = bits << 2 | 1;                                          // no whole second, marker
                bits = bits << 15 | static_cast<std::uint32_t>(packet->pts % fixture.timeBase);
                bits = (bits << 2 | 2) << 11 | 0x3ff; // marker, not coded, stuffing
                const std::uint8_t header[8] = {0, 0, 1, 0xb6, static_cast<std::uint8_t>(bits >> 24),
                                                static_cast<std::uint8_t>(bits >> 16), static_cast<std::uint8_t>(bits >> 8),
                                                static_cast<std::uint8_t>(bits)};
                CHECK(packet->size >= 8 && av_packet_make_writable(packet) >= 0);
                std::memcpy(packet->data, header, sizeof header);
                av_shrink_packet(packet, sizeof header);
            }
            av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
            packet->stream_index = 0;
            CHECK(av_interleaved_write_frame(file, packet) >= 0);
        }
    }
    CHECK(av_write_trailer(file) >= 0);
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&codec);
    avio_closep(&file->pb);
    avformat_free_context(file);
}

void write(const std::filesystem::path& path, const AudioFixture& fixture) {
    const std::string name = path.string();
    AVFormatContext* file = nullptr;
    CHECK(avformat_alloc_output_context2(&file, nullptr, nullptr, name.c_str()) >= 0);
    const AVCodec* encoder = avcodec_find_encoder_by_name(fixture.codec.c_str());
    CHECK(encoder);
    AVCodecContext* codec = avcodec_alloc_context3(encoder);
    const bool planar = fixture.codec == "aac";
    codec->sample_fmt = planar                          ? AV_SAMPLE_FMT_FLTP
                        : fixture.codec == "pcm_f32le"  ? AV_SAMPLE_FMT_FLT
                        : fixture.codec == "pcm_s24le"  ? AV_SAMPLE_FMT_S32
                                                        : AV_SAMPLE_FMT_S16;
    codec->sample_rate = fixture.rate;
    codec->time_base = {1, fixture.rate};
    codec->bit_rate = 256000;
    av_channel_layout_default(&codec->ch_layout, 2);
    if (file->oformat->flags & AVFMT_GLOBALHEADER) codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    CHECK(avcodec_open2(codec, encoder, nullptr) >= 0);
    AVStream* stream = avformat_new_stream(file, nullptr);
    stream->time_base = codec->time_base;
    CHECK(avcodec_parameters_from_context(stream->codecpar, codec) >= 0);
    CHECK(avio_open(&file->pb, name.c_str(), AVIO_FLAG_WRITE) >= 0);
    CHECK(avformat_write_header(file, nullptr) >= 0);
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    const std::size_t total = fixture.samples.size() / 2;
    const std::size_t step = codec->frame_size ? static_cast<std::size_t>(codec->frame_size) : 1024;
    for (std::size_t at = 0;; at += step) {
        const bool more = at < total;
        if (more) {
            const std::size_t count = std::min(step, total - at);
            frame->format = codec->sample_fmt;
            frame->nb_samples = static_cast<int>(count);
            frame->sample_rate = fixture.rate;
            CHECK(av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout) >= 0);
            CHECK(av_frame_get_buffer(frame, 0) >= 0);
            for (std::size_t i = 0; i < count * 2; ++i) {
                const float value = fixture.samples[at * 2 + i];
                if (planar) reinterpret_cast<float*>(frame->data[i % 2])[i / 2] = value;
                else if (codec->sample_fmt == AV_SAMPLE_FMT_FLT) reinterpret_cast<float*>(frame->data[0])[i] = value;
                else if (codec->sample_fmt == AV_SAMPLE_FMT_S32)
                    reinterpret_cast<std::int32_t*>(frame->data[0])[i] = static_cast<std::int32_t>(value * 32768.0f) * 65536;
                else reinterpret_cast<std::int16_t*>(frame->data[0])[i] = static_cast<std::int16_t>(value * 32768.0f);
            }
            frame->pts = static_cast<std::int64_t>(at) + (static_cast<std::int64_t>(at) >= fixture.gapAt ? fixture.gap : 0);
        }
        CHECK(avcodec_send_frame(codec, more ? frame : nullptr) >= 0);
        if (more) av_frame_unref(frame);
        while (avcodec_receive_packet(codec, packet) >= 0) {
            av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
            packet->stream_index = 0;
            CHECK(av_interleaved_write_frame(file, packet) >= 0);
        }
        if (!more) break;
    }
    CHECK(av_write_trailer(file) >= 0);
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&codec);
    avio_closep(&file->pb);
    avformat_free_context(file);
}

void mux(const std::filesystem::path& out, const std::vector<std::filesystem::path>& parts) {
    AVFormatContext* target = nullptr;
    const std::string name = out.string();
    CHECK(avformat_alloc_output_context2(&target, nullptr, nullptr, name.c_str()) >= 0);
    std::vector<AVFormatContext*> sources(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        CHECK(avformat_open_input(&sources[i], parts[i].string().c_str(), nullptr, nullptr) >= 0);
        CHECK(avformat_find_stream_info(sources[i], nullptr) >= 0);
        AVStream* stream = avformat_new_stream(target, nullptr);
        CHECK(stream && avcodec_parameters_copy(stream->codecpar, sources[i]->streams[0]->codecpar) >= 0);
        stream->codecpar->codec_tag = 0;
        stream->time_base = sources[i]->streams[0]->time_base;
        stream->avg_frame_rate = sources[i]->streams[0]->avg_frame_rate;
    }
    CHECK(avio_open(&target->pb, name.c_str(), AVIO_FLAG_WRITE) >= 0);
    CHECK(avformat_write_header(target, nullptr) >= 0);
    AVPacket* packet = av_packet_alloc();
    for (std::size_t i = 0; i < parts.size(); ++i)
        while (av_read_frame(sources[i], packet) >= 0) {
            av_packet_rescale_ts(packet, sources[i]->streams[0]->time_base, target->streams[i]->time_base);
            packet->stream_index = static_cast<int>(i);
            packet->pos = -1;
            CHECK(av_interleaved_write_frame(target, packet) >= 0);
        }
    CHECK(av_write_trailer(target) >= 0);
    av_packet_free(&packet);
    for (auto& source : sources) avformat_close_input(&source);
    avio_closep(&target->pb);
    avformat_free_context(target);
}
