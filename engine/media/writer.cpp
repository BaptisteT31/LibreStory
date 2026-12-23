// SPDX-License-Identifier: GPL-3.0-only
#include "engine/media/writer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "engine/media/ffmpeg.hpp"

namespace librestory {

using namespace media;

namespace {

struct FreeScaler {
    void operator()(SwsContext* context) const { sws_free_context(&context); }
};
struct FreeOutput {
    void operator()(AVFormatContext* output) const {
        if (output->pb) avio_closep(&output->pb);
        avformat_free_context(output);
    }
};

// A full disk and a broken encoder need different advice.
void written(int code) {
    if (code < 0) throw Failed{Error::WriteFailed};
}
void encoded(int code) {
    if (code < 0) throw Failed{Error::EncodeFailed};
}

AVRational inverse(const Rational& rate) {
    constexpr std::int64_t largest = 1 << 30;
    if (rate.num() <= 0 || rate.num() > largest || rate.den() > largest) throw Failed{Error::InvalidArgument};
    return {static_cast<int>(rate.den()), static_cast<int>(rate.num())};
}

template <class Body>
std::optional<Error> attempt(Body&& body) {
    const auto result = guarded([&] {
        body();
        return true;
    });
    return result ? std::nullopt : std::optional{result.error()};
}

} // namespace

std::int64_t goodBitRate(int width, int height, const Rational& frameRate) {
    const double rate = static_cast<double>(frameRate.num()) / static_cast<double>(frameRate.den());
    const double pixels = static_cast<double>(width) * height;
    return std::max<std::int64_t>(1'000'000, std::llround(16e6 * std::pow(pixels / (1920. * 1080), 0.75) * std::pow(std::max(rate, 1.) / 30, 0.75)));
}

struct MediaWriter::State {
    std::unique_ptr<AVFormatContext, FreeOutput> output;
    Codec video, audio;
    bool hardware = false;
    std::unique_ptr<SwsContext, FreeScaler> scaler;
    std::int64_t frames = 0, samples = 0;
    std::vector<Frame> targets; // converted pictures, used again once the encoder is done with them
    std::vector<float> waiting; // sound that does not fill a block yet

    State(const std::filesystem::path& path, const WriterSettings& settings) {
        av_log_set_level(AV_LOG_QUIET);
        if (settings.width <= 0 || settings.height <= 0 || settings.width % 2 || settings.height % 2 || settings.sampleRate <= 0)
            throw Failed{Error::InvalidArgument};
        const std::u8string name = path.u8string();
        const std::string url = "file:" + std::string(name.begin(), name.end());
        AVFormatContext* raw = nullptr;
        avformat_alloc_output_context2(&raw, nullptr, settings.lossless ? "matroska" : "mp4", url.c_str());
        if (!raw) throw std::bad_alloc();
        output.reset(raw);
        openVideo(settings);
        openAudio(settings);
        for (const auto* encoder : {video.get(), audio.get()}) {
            AVStream* stream = avformat_new_stream(output.get(), nullptr);
            if (!stream) throw std::bad_alloc();
            encoded(avcodec_parameters_from_context(stream->codecpar, encoder));
            stream->time_base = encoder->time_base;
            if (encoder == video.get()) stream->avg_frame_rate = encoder->framerate;
        }
        written(avio_open(&output->pb, url.c_str(), AVIO_FLAG_WRITE));
        written(avformat_write_header(output.get(), nullptr));
    }

    Codec prepare(const char* name) const {
        const AVCodec* codec = avcodec_find_encoder_by_name(name);
        if (!codec) throw Failed{Error::UnsupportedMedia};
        Codec encoder(avcodec_alloc_context3(codec));
        if (!encoder) throw std::bad_alloc();
        if (output->oformat->flags & AVFMT_GLOBALHEADER) encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        return encoder;
    }

    void openVideo(const WriterSettings& settings) {
        const auto open = [&](bool gpu) {
            video = prepare(settings.lossless ? "ffv1" : "h264_mf");
            video->width = settings.width;
            video->height = settings.height;
            video->time_base = inverse(settings.frameRate);
            video->framerate = {video->time_base.den, video->time_base.num};
            video->color_primaries = AVCOL_PRI_BT709;
            video->color_trc = AVCOL_TRC_BT709;
            const double rate = av_q2d(video->framerate);
            if (settings.lossless) {
                video->pix_fmt = AV_PIX_FMT_0RGB32;
                video->colorspace = AVCOL_SPC_RGB;
                video->color_range = AVCOL_RANGE_JPEG;
                video->level = 3; // slices with checksums, on several threads
                video->slices = 16;
                video->gop_size = 1;
                video->thread_count = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
            } else {
                video->profile = AV_PROFILE_H264_HIGH;
                video->pix_fmt = AV_PIX_FMT_NV12;
                video->colorspace = AVCOL_SPC_BT709;
                video->color_range = AVCOL_RANGE_MPEG;
                video->chroma_sample_location = AVCHROMA_LOC_LEFT;
                video->gop_size = std::max(1, static_cast<int>(std::lround(rate * 2)));
                video->bit_rate = settings.bitRate > 0 ? settings.bitRate : goodBitRate(settings.width, settings.height, settings.frameRate);
                av_opt_set_int(video->priv_data, "hw_encoding", gpu, 0);
            }
            return avcodec_open2(video.get(), nullptr, nullptr) >= 0;
        };
        hardware = !settings.lossless && settings.hardware && open(true);
        if (!hardware && !open(false)) throw Failed{Error::UnsupportedMedia};
        scaler.reset(sws_alloc_context());
        if (!scaler) throw std::bad_alloc();
        scaler->threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        scaler->flags = SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INP;
        scaler->src_w = scaler->dst_w = settings.width;
        scaler->src_h = scaler->dst_h = settings.height;
        scaler->src_format = AV_PIX_FMT_0RGB32;
        scaler->dst_format = video->pix_fmt;
        if (!settings.lossless) { // on the left, as players expect
            scaler->dst_h_chr_pos = 0;
            scaler->dst_v_chr_pos = 128;
        }
        encoded(sws_init_context(scaler.get(), nullptr, nullptr));
        if (!settings.lossless)
            encoded(sws_setColorspaceDetails(scaler.get(), sws_getCoefficients(SWS_CS_DEFAULT), 1,
                                             sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16));
    }

    void openAudio(const WriterSettings& settings) {
        audio = prepare(settings.lossless ? "flac" : "aac");
        audio->sample_rate = settings.sampleRate;
        audio->time_base = {1, settings.sampleRate};
        audio->ch_layout = AV_CHANNEL_LAYOUT_STEREO;
        audio->sample_fmt = settings.lossless ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_FLTP;
        if (settings.lossless) audio->bits_per_raw_sample = 24;
        else audio->bit_rate = MediaWriter::soundBitRate;
        if (avcodec_open2(audio.get(), nullptr, nullptr) < 0) throw Failed{Error::UnsupportedMedia};
    }

    // Null at the end, to get what the encoder still holds.
    void send(AVCodecContext* encoder, int stream, const AVFrame* frame) {
        encoded(avcodec_send_frame(encoder, frame));
        const Packet packet(av_packet_alloc());
        if (!packet) throw std::bad_alloc();
        while (true) {
            const int code = avcodec_receive_packet(encoder, packet.get());
            if (code == AVERROR(EAGAIN) || code == AVERROR_EOF) return;
            encoded(code);
            packet->stream_index = stream;
            av_packet_rescale_ts(packet.get(), encoder->time_base, output->streams[stream]->time_base);
            written(av_interleaved_write_frame(output.get(), packet.get()));
        }
    }

    void picture(const Image& image) {
        if (image.width != video->width || image.height != video->height ||
            image.pixels.size() != static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height))
            throw Failed{Error::InvalidArgument};
        const Frame source(av_frame_alloc());
        if (!source) throw std::bad_alloc();
        auto free = std::find_if(targets.begin(), targets.end(), [](const Frame& frame) { return av_frame_is_writable(frame.get()) > 0; });
        if (free == targets.end()) {
            Frame made(av_frame_alloc());
            if (!made) throw std::bad_alloc();
            made->width = video->width;
            made->height = video->height;
            made->format = video->pix_fmt;
            if (av_frame_get_buffer(made.get(), 0) < 0) throw std::bad_alloc();
            free = targets.insert(targets.end(), std::move(made));
        }
        AVFrame* const target = free->get();
        source->width = image.width;
        source->height = image.height;
        source->format = AV_PIX_FMT_0RGB32;
        // The scaler only reads it, but it wants a counted buffer.
        source->data[0] = reinterpret_cast<std::uint8_t*>(const_cast<std::uint32_t*>(image.pixels.data()));
        source->linesize[0] = image.width * 4;
        source->buf[0] = av_buffer_create(source->data[0], image.pixels.size() * 4, [](void*, std::uint8_t*) {}, nullptr,
                                          AV_BUFFER_FLAG_READONLY);
        if (!source->buf[0]) throw std::bad_alloc();
        encoded(sws_scale_frame(scaler.get(), target, source.get()));
        target->color_primaries = video->color_primaries;
        target->color_trc = video->color_trc;
        target->colorspace = video->colorspace;
        target->color_range = video->color_range;
        target->chroma_location = video->chroma_sample_location;
        target->pts = frames++;
        target->duration = 1;
        send(video.get(), 0, target);
    }

    void sound(std::span<const float> stereo, bool last) {
        waiting.insert(waiting.end(), stereo.begin(), stereo.end());
        const auto block = static_cast<std::size_t>(audio->frame_size);
        std::size_t done = 0;
        for (std::size_t left; (left = waiting.size() / 2 - done) >= block || (last && left); ) {
            const std::size_t count = std::min(left, block);
            const Frame frame(av_frame_alloc());
            if (!frame) throw std::bad_alloc();
            frame->format = audio->sample_fmt;
            frame->nb_samples = static_cast<int>(count);
            frame->sample_rate = audio->sample_rate;
            encoded(av_channel_layout_copy(&frame->ch_layout, &audio->ch_layout));
            encoded(av_frame_get_buffer(frame.get(), 0));
            for (std::size_t i = 0; i < count * 2; ++i) {
                const float value = std::clamp(waiting[done * 2 + i], -1.f, 1.f);
                if (audio->sample_fmt == AV_SAMPLE_FMT_FLTP) {
                    std::memcpy(frame->extended_data[i % 2] + i / 2 * 4, &value, 4);
                } else {
                    // 24 bits at the top of 32.
                    const auto level = std::clamp(std::lrint(value * 8388608.0), -8388608l, 8388607l);
                    const auto wide = static_cast<std::int32_t>(level) * 256;
                    std::memcpy(frame->data[0] + i * 4, &wide, 4);
                }
            }
            frame->pts = samples;
            samples += static_cast<std::int64_t>(count);
            done += count;
            send(audio.get(), 1, frame.get());
        }
        waiting.erase(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(done * 2));
    }

    void finish() {
        sound({}, true);
        send(video.get(), 0, nullptr);
        send(audio.get(), 1, nullptr);
        written(av_write_trailer(output.get()));
        written(avio_closep(&output->pb));
    }
};

MediaWriter::MediaWriter(std::unique_ptr<State> state) : state_(std::move(state)) {}
MediaWriter::MediaWriter(MediaWriter&&) noexcept = default;
MediaWriter& MediaWriter::operator=(MediaWriter&&) noexcept = default;
MediaWriter::~MediaWriter() = default;

Result<MediaWriter> MediaWriter::create(const std::filesystem::path& path, const WriterSettings& settings) {
    return guarded([&] { return MediaWriter(std::make_unique<State>(path, settings)); });
}

bool MediaWriter::hardware() const { return state_->hardware; }

std::optional<Error> MediaWriter::picture(const Image& image) {
    return attempt([&] { state_->picture(image); });
}

std::optional<Error> MediaWriter::sound(std::span<const float> stereo) {
    if (stereo.size() % 2) return Error::InvalidArgument;
    return attempt([&] { state_->sound(stereo, false); });
}

std::optional<Error> MediaWriter::finish() {
    return attempt([&] { state_->finish(); });
}

} // namespace librestory
