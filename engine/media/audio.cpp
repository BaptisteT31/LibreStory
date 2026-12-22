// SPDX-License-Identifier: GPL-3.0-only
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>

#include "engine/media/ffmpeg.hpp"
#include "engine/media/media.hpp"

namespace librestory {

using namespace media;

namespace {

// Little-endian field of the side data that lists samples to skip.
std::int64_t word(const std::uint8_t* data) {
    return static_cast<std::int64_t>(AV_RL32(data));
}

template <class T>
float scaled(T value) {
    if constexpr (std::is_floating_point_v<T>) return static_cast<float>(value);
    else if constexpr (std::is_same_v<T, std::uint8_t>) return static_cast<float>(value - 128) / 128.0f;
    else return static_cast<float>(static_cast<double>(value) / -static_cast<double>(std::numeric_limits<T>::min()));
}

template <class T>
void convert(const AVFrame& frame, int channels, std::vector<float>& out) {
    const bool planar = av_sample_fmt_is_planar(static_cast<AVSampleFormat>(frame.format));
    for (int i = 0; i < frame.nb_samples; ++i)
        for (int c = 0; c < channels; ++c) {
            T value;
            const std::uint8_t* data = planar ? frame.extended_data[c] + static_cast<std::size_t>(i) * sizeof(T)
                                              : frame.extended_data[0] +
                                                    static_cast<std::size_t>(i * channels + c) * sizeof(T);
            std::memcpy(&value, data, sizeof(T));
            out.push_back(scaled(value));
        }
}

void append(const AVFrame& frame, int channels, std::vector<float>& out) {
    switch (av_get_packed_sample_fmt(static_cast<AVSampleFormat>(frame.format))) {
    case AV_SAMPLE_FMT_U8: return convert<std::uint8_t>(frame, channels, out);
    case AV_SAMPLE_FMT_S16: return convert<std::int16_t>(frame, channels, out);
    case AV_SAMPLE_FMT_S32: return convert<std::int32_t>(frame, channels, out);
    case AV_SAMPLE_FMT_FLT: return convert<float>(frame, channels, out);
    case AV_SAMPLE_FMT_DBL: return convert<double>(frame, channels, out);
    default: throw Failed{Error::UnsupportedMedia};
    }
}

} // namespace

struct AudioReader::State {
    struct Entry {
        std::int64_t position; // first sample
        std::int64_t pts;
    };
    static constexpr std::size_t maximumPackets = 50'000'000;
    // Packets decoded before a target so that overlap, prediction and the bit
    // reservoir of MP3 settle. Opus asks for 80 ms, which 2.5 ms packets reach at 32.
    static constexpr std::size_t preroll = 32;

    Guard guard; // referenced by the format context, so this object never moves
    ReadLimits limits;
    Format file;
    Codec codec;
    Packet packet{av_packet_alloc()};
    Frame frame{av_frame_alloc()};
    int stream = 0;
    int rate = 0;
    int channels = 0;
    std::vector<Entry> entries;
    std::int64_t start = 0;
    std::int64_t end = 0;

    std::size_t next = 0;       // entry that the next packet belongs to
    bool placed = false;        // false after an interrupted or failed request
    std::vector<float> decoded; // samples of entry next - 1
    bool lost = false;          // that entry did not decode
    std::int64_t priming = 0;   // samples that the decoder asks to skip in it

    static std::unique_ptr<State> make(const std::filesystem::path&, int stream, std::stop_token, const ReadLimits&);

    bool advance() {
        while (true) {
            guard.check();
            const int read = av_read_frame(file.get(), packet.get());
            if (read == AVERROR_EOF) return false;
            guard.check();
            if (read < 0) throw Failed{Error::DecodeFailed};
            if (packet->stream_index == stream) return true;
            av_packet_unref(packet.get());
        }
    }

    // Decodes the current packet. These decoders return its samples at once.
    void decode() {
        decoded.clear();
        priming = 0;
        const int sent = avcodec_send_packet(codec.get(), packet.get());
        av_packet_unref(packet.get());
        lost = sent < 0;
        while (true) {
            const int got = avcodec_receive_frame(codec.get(), frame.get());
            if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) return;
            if (got < 0) {
                lost = true;
                return;
            }
            if (frame->ch_layout.nb_channels != channels || frame->sample_rate != rate)
                throw Failed{Error::UnsupportedMedia}; // the format changes inside the stream
            if (const auto* skip = av_frame_get_side_data(frame.get(), AV_FRAME_DATA_SKIP_SAMPLES); skip && skip->size >= 8)
                priming += word(skip->data);
            append(*frame, channels, decoded);
        }
    }

    std::int64_t samples() const { return static_cast<std::int64_t>(decoded.size()) / channels; }

    // A flush keeps some state, such as the window shape of AAC, so the first
    // samples would depend on earlier requests. A new decoder has no past.
    void restart() {
        const AVStream& source = *file->streams[stream];
        const AVCodec* decoder = avcodec_find_decoder(source.codecpar->codec_id);
        if (!decoder) throw Failed{Error::UnsupportedMedia};
        codec.reset(avcodec_alloc_context3(decoder));
        if (!codec) throw std::bad_alloc();
        if (avcodec_parameters_to_context(codec.get(), source.codecpar) < 0) throw Failed{Error::UnsupportedMedia};
        codec->pkt_timebase = source.time_base;
        codec->thread_count = 1; // one packet in, its samples out
        codec->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL; // the index applies priming and padding
        if (avcodec_open2(codec.get(), decoder, nullptr) < 0) throw Failed{Error::UnsupportedMedia};
    }

    void seek(std::int64_t anchor) {
        if (av_seek_frame(file.get(), stream, anchor, AVSEEK_FLAG_BACKWARD) < 0) {
            guard.check();
            throw Failed{Error::DecodeFailed};
        }
        restart();
    }

    // Samples in a packet if the codec fixes it, otherwise 0.
    int fixedLength(int bytes) const {
        return av_get_audio_frame_duration2(file->streams[stream]->codecpar, bytes);
    }

    // The declared length can be wrong, for example for AAC with band
    // replication. Compare it with the first decoded packets.
    bool lengthsAreFixed() {
        bool fixed = true;
        for (int i = 0; fixed && i < 4 && advance(); ++i) {
            const int length = fixedLength(packet->size);
            decode();
            fixed = length > 0 && (lost || samples() == length);
        }
        av_packet_unref(packet.get());
        return fixed;
    }

    void index(bool fixed) {
        const AVStream& source = *file->streams[stream];
        const Rational toSamples = rational(source.time_base, Rational{1}) * Rational{rate};
        const std::int64_t tolerance = floor(toSamples) + 2; // one tick of the container
        std::int64_t expected = 0, skipped = 0, padding = 0;
        while (advance()) {
            if (packet->pts == AV_NOPTS_VALUE || entries.size() == maximumPackets) throw Failed{Error::UnsupportedMedia};
            Entry entry{floor(Rational{packet->pts} * toSamples + Rational{1, 2}), packet->pts};
            std::size_t size = 0;
            const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &size);
            const bool trims = side && size >= 8;
            padding = trims ? word(side + 4) : 0;
            const std::int64_t declared = trims ? word(side) : 0;
            std::int64_t length = fixedLength(packet->size);
            if (fixed) av_packet_unref(packet.get());
            else {
                decode();
                length = samples();
            }
            if (entries.empty()) {
                // The Vorbis decoder, not the container, knows its priming.
                skipped = fixed ? declared : std::max(declared, priming);
                // The first audible sample is at zero, except for container rounding.
                if (std::abs(entry.position + skipped) <= tolerance) entry.position = -skipped;
            } else {
                if (entry.pts < entries.back().pts) throw Failed{Error::UnsupportedMedia};
                // Timestamps can be rounded, sample counts are not. Follow the
                // timestamps only across a real gap or overlap.
                if (std::abs(entry.position - expected) <= tolerance) entry.position = expected;
                else entry.position = std::max(entry.position, entries.back().position);
            }
            entries.push_back(entry);
            expected = checkedAdd(entry.position, length);
        }
        if (entries.empty()) throw Failed{Error::UnsupportedMedia};
        start = entries.front().position + skipped;
        end = expected - padding;
        if (end <= start) throw Failed{Error::UnsupportedMedia};
    }

    // Decodes entry `next` and moves on.
    void step() {
        if (!advance()) {
            // Damage can hide packets that the index saw.
            decoded.clear();
            lost = true;
        } else decode();
        ++next;
    }

    // Leaves the packet of the entry decoded.
    void place(std::size_t entry) {
        std::size_t from = entry - std::min(entry, preroll);
        while (from > 0 && entries[from - 1].pts == entries[from].pts) --from; // several packets of one block
        const Entry& want = entries[from];
        std::int64_t anchor = want.pts;
        std::int64_t backoff = std::max<std::int64_t>(1, floor(Rational{1} / rational(file->streams[stream]->time_base, Rational{1})));
        for (int attempt = 1;; ++attempt) {
            if (attempt > limits.attempts) throw Failed{Error::LimitReached};
            seek(attempt == limits.attempts ? entries.front().pts : anchor);
            bool found = false;
            while (advance()) {
                found = packet->pts == want.pts;
                if (found || (packet->pts != AV_NOPTS_VALUE && packet->pts > want.pts)) break;
                av_packet_unref(packet.get());
            }
            if (found) break;
            av_packet_unref(packet.get());
            anchor = std::max(entries.front().pts, checkedSub(anchor, backoff));
            backoff *= 2;
        }
        decode();
        next = from + 1;
        while (next <= entry) step();
    }

    void fill(AudioBlock& block, std::int64_t last) {
        // Entry that holds the first sample, or the one before a gap.
        const auto after = std::upper_bound(entries.begin(), entries.end(), block.first,
                                            [](std::int64_t sample, const Entry& e) { return sample < e.position; });
        const std::size_t entry = after == entries.begin() ? 0 : static_cast<std::size_t>(after - entries.begin()) - 1;
        const bool forward = placed && entry + 1 >= next && entry < next + preroll;
        placed = false; // until this succeeds
        if (!forward) place(entry);
        while (next <= entry) step();
        while (true) {
            const std::int64_t position = entries[next - 1].position;
            const std::int64_t from = std::max(block.first, position), to = std::min(last, position + samples());
            if (from < to)
                std::copy_n(decoded.begin() + (from - position) * channels, (to - from) * channels,
                            block.samples.begin() + (from - block.first) * channels);
            block.damaged = block.damaged || lost;
            if (next == entries.size() || entries[next].position >= last) break;
            step();
        }
        placed = true;
    }
};

std::unique_ptr<AudioReader::State> AudioReader::State::make(const std::filesystem::path& path, int stream,
                                                             std::stop_token stop, const ReadLimits& limits) {
    auto state = std::make_unique<State>();
    if (!state->packet || !state->frame) throw std::bad_alloc();
    state->limits = limits;
    state->guard.begin(std::move(stop), limits.open);
    state->file = openFile(path, state->guard);
    if (stream < 0 || static_cast<unsigned>(stream) >= state->file->nb_streams) throw Failed{Error::InvalidArgument};
    for (unsigned i = 0; i < state->file->nb_streams; ++i)
        if (static_cast<int>(i) != stream) state->file->streams[i]->discard = AVDISCARD_ALL;
    const AVStream& source = *state->file->streams[stream];
    if (source.codecpar->codec_type != AVMEDIA_TYPE_AUDIO) throw Failed{Error::InvalidArgument};
    state->stream = stream;
    state->restart();
    state->rate = state->codec->sample_rate;
    state->channels = state->codec->ch_layout.nb_channels;
    if (state->rate <= 0 || state->channels <= 0 || state->channels > 64) throw Failed{Error::UnsupportedMedia};
    return state;
}

AudioReader::AudioReader(std::unique_ptr<State> state) : state_(std::move(state)) {}
AudioReader::AudioReader(AudioReader&&) noexcept = default;
AudioReader& AudioReader::operator=(AudioReader&&) noexcept = default;
AudioReader::~AudioReader() = default;

Result<AudioReader> AudioReader::open(const std::filesystem::path& path, int stream, std::stop_token stop,
                                      const ReadLimits& limits) {
    return guarded([&] {
        // The first pass consumes packets, so the index starts on a new one.
        const bool fixed = State::make(path, stream, stop, limits)->lengthsAreFixed();
        auto state = State::make(path, stream, std::move(stop), limits);
        state->index(fixed);
        return AudioReader(std::move(state));
    });
}

int AudioReader::rate() const { return state_->rate; }
int AudioReader::channels() const { return state_->channels; }
std::int64_t AudioReader::start() const { return state_->start; }
std::int64_t AudioReader::end() const { return state_->end; }

Result<AudioBlock> AudioReader::read(std::int64_t first, int count, std::stop_token stop) {
    State& state = *state_;
    if (count <= 0 || count > state.rate * 60LL) return Error::InvalidArgument;
    if (first < state.start || first >= state.end || count > state.end - first) return Error::OutsideSource;
    return guarded([&] {
        state.guard.begin(std::move(stop), state.limits.request);
        state.guard.check();
        AudioBlock block;
        block.first = first;
        block.channels = state.channels;
        block.samples.resize(static_cast<std::size_t>(count) * static_cast<std::size_t>(state.channels));
        state.fill(block, first + count);
        return block;
    });
}

} // namespace librestory
