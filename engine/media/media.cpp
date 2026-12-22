// SPDX-License-Identifier: GPL-3.0-only
#include "engine/media/media.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

// The headers of FFmpeg do not pass the warnings of this project.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wpedantic"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
}
#pragma GCC diagnostic pop

namespace librestory {
namespace {

using Clock = std::chrono::steady_clock;

// Thrown inside this file only. The public functions convert it to a Result.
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

Rational rational(AVRational value, Rational fallback) {
    return value.num > 0 && value.den > 0 ? Rational{value.num, value.den} : fallback;
}

std::string text(const char* name) { return name ? name : "unknown"; }

Format openFile(const std::filesystem::path& path, Guard& guard) {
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
    guard.check();
    if (opened < 0) throw Failed{Error::UnsupportedMedia};
    Format file(raw);
    const int analyzed = avformat_find_stream_info(file.get(), nullptr);
    guard.check();
    if (analyzed < 0) throw Failed{Error::UnsupportedMedia};
    return file;
}

int rotation(const AVCodecParameters& parameters) {
    const auto* data = av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data,
                                               AV_PKT_DATA_DISPLAYMATRIX);
    if (!data || data->size < 9 * sizeof(std::int32_t)) return 0;
    const double angle = -av_display_rotation_get(reinterpret_cast<const std::int32_t*>(data->data));
    if (!std::isfinite(angle)) return 0;
    return ((static_cast<int>(std::lround(angle / 90)) % 4 + 4) % 4) * 90;
}

StreamInfo describe(const AVStream& stream) {
    const AVCodecParameters& parameters = *stream.codecpar;
    StreamInfo info;
    info.index = stream.index;
    info.codec = text(avcodec_get_name(parameters.codec_id));
    info.decodable = avcodec_find_decoder(parameters.codec_id) != nullptr;
    info.timeBase = rational(stream.time_base, Rational{1});
    if (parameters.codec_type == AVMEDIA_TYPE_VIDEO && !(stream.disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        info.kind = StreamKind::Video;
        info.width = parameters.width;
        info.height = parameters.height;
        info.pixelAspect = rational(stream.sample_aspect_ratio.num ? stream.sample_aspect_ratio
                                                                   : parameters.sample_aspect_ratio,
                                    Rational{1});
        info.rotation = rotation(parameters);
        info.pixelFormat = text(av_get_pix_fmt_name(static_cast<AVPixelFormat>(parameters.format)));
        info.primaries = text(av_color_primaries_name(parameters.color_primaries));
        info.transfer = text(av_color_transfer_name(parameters.color_trc));
        info.matrix = text(av_color_space_name(parameters.color_space));
        info.range = text(av_color_range_name(parameters.color_range));
    } else if (parameters.codec_type == AVMEDIA_TYPE_AUDIO) {
        info.kind = StreamKind::Audio;
        info.sampleRate = parameters.sample_rate;
        info.channels = parameters.ch_layout.nb_channels;
    }
    return info;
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

} // namespace

Result<MediaInfo> probe(const std::filesystem::path& path, std::stop_token stop, const ReadLimits& limits) {
    return guarded([&] {
        Guard guard;
        guard.begin(std::move(stop), limits.open);
        const Format file = openFile(path, guard);
        MediaInfo info;
        info.container = text(file->iformat->name);
        for (unsigned i = 0; i < file->nb_streams; ++i) info.streams.push_back(describe(*file->streams[i]));
        return info;
    });
}

struct VideoReader::State {
    struct Key {
        std::int64_t pts;
        std::int64_t dts;
    };

    static constexpr std::size_t maximumPictures = 10'000'000; // 46 hours at 60 fps

    Guard guard; // referenced by the format context, so this object never moves
    ReadLimits limits;
    Format file;
    Codec codec;
    Packet packet{av_packet_alloc()};
    Frame frame{av_frame_alloc()};
    int stream = 0;
    Rational timeBase;
    std::vector<std::int64_t> times; // presentation order
    std::vector<Key> keys;           // presentation order
    std::int64_t end = 0;
    std::optional<FrameTimes> map;
    std::optional<std::size_t> last; // picture returned by the previous request
    std::uint64_t decoded = 0;

    // Reads one packet of the stream. False at the end of the file.
    bool next() {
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

    // ponytail: reads every packet of the file. Use the container's own index
    // when opening very long recordings becomes slow.
    void index() {
        std::int64_t latest = 0, duration = 0; // of the last picture shown
        while (next()) {
            const std::int64_t pts = packet->pts;
            const std::int64_t dts = packet->dts == AV_NOPTS_VALUE ? pts : packet->dts; // Matroska stores none
            const bool key = packet->flags & AV_PKT_FLAG_KEY;
            // Edit lists mark pictures that are decoded but never shown.
            const bool shown = !(packet->flags & AV_PKT_FLAG_DISCARD);
            const std::int64_t length = packet->duration;
            av_packet_unref(packet.get());
            if (pts == AV_NOPTS_VALUE) throw Failed{Error::UnsupportedMedia};
            if (key) keys.push_back({pts, dts});
            if (!shown) continue;
            if (times.empty() || pts > latest) {
                latest = pts;
                duration = length;
            }
            if (times.size() == maximumPictures) throw Failed{Error::LimitReached};
            times.push_back(pts);
        }
        if (times.empty() || keys.empty()) throw Failed{Error::UnsupportedMedia};
        std::sort(times.begin(), times.end());
        std::sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) { return a.pts < b.pts; });
        end = checkedAdd(times.back(), std::max<std::int64_t>(1, duration));
        const auto made = FrameTimes::make(times, end);
        if (!made) throw Failed{Error::UnsupportedMedia}; // two pictures at one time
        map = *made;
    }

    void seek(std::int64_t anchor) {
        if (av_seek_frame(file.get(), stream, anchor, AVSEEK_FLAG_BACKWARD) < 0) {
            guard.check();
            throw Failed{Error::DecodeFailed};
        }
        avcodec_flush_buffers(codec.get());
        // FFmpeg 9.1 can return pictures from before a flush. They are not ours.
        while (avcodec_receive_frame(codec.get(), frame.get()) >= 0) av_frame_unref(frame.get());
    }

    // Reads up to the wanted keyframe. False if the container landed after it.
    bool land(const Key& want) {
        while (next()) {
            if ((packet->flags & AV_PKT_FLAG_KEY) && packet->pts == want.pts) return true;
            const bool past = packet->dts != AV_NOPTS_VALUE ? packet->dts >= want.dts
                                                            : (packet->flags & AV_PKT_FLAG_KEY) && packet->pts > want.pts;
            av_packet_unref(packet.get());
            if (past) return false;
        }
        return false;
    }

    void send(const AVPacket* data) {
        const int sent = avcodec_send_packet(codec.get(), data);
        av_packet_unref(packet.get());
        if (sent < 0 && sent != AVERROR_EOF) throw Failed{Error::DecodeFailed};
    }

    enum class Search { Found, StartedLate };

    // Decodes forward to the target. A picture is accepted by its timestamp only.
    Search decode(std::int64_t target, bool pending, bool sawEarlier, std::uint64_t budget) {
        while (true) {
            guard.check();
            if (pending) {
                send(packet.get());
                pending = false;
            }
            const int got = avcodec_receive_frame(codec.get(), frame.get());
            if (got == AVERROR(EAGAIN)) {
                if (next()) pending = true;
                else send(nullptr);
                continue;
            }
            if (got == AVERROR_EOF) throw Failed{Error::NoPicture};
            if (got < 0) throw Failed{Error::DecodeFailed};
            if (++decoded > budget) throw Failed{Error::LimitReached};
            const std::int64_t pts = frame->best_effort_timestamp;
            if (pts == AV_NOPTS_VALUE) throw Failed{Error::DecodeFailed};
            if (pts == target) return Search::Found;
            if (pts > target) {
                // Output on both sides of the target proves that it is missing.
                if (sawEarlier) throw Failed{Error::NoPicture};
                return Search::StartedLate;
            }
            sawEarlier = true;
        }
    }

    void find(std::size_t index) {
        const std::int64_t target = times[index];
        const std::uint64_t budget = decoded + static_cast<std::uint64_t>(limits.pictures);
        const auto previous = std::exchange(last, std::nullopt); // unknown until this succeeds
        auto key = std::upper_bound(keys.begin(), keys.end(), target,
                                    [](std::int64_t time, const Key& k) { return time < k.pts; });
        // Continue forward, unless a keyframe lies between here and the target.
        if (previous && *previous < index && (key == keys.begin() || std::prev(key)->pts <= times[*previous])) {
            if (decode(target, false, true, budget) == Search::Found) return;
        }
        std::int64_t backoff = std::max<std::int64_t>(1, floor(Rational{1} / timeBase));
        for (int attempt = 0; key != keys.begin();) {
            const Key& want = *--key;
            std::int64_t anchor = std::min(want.pts, want.dts);
            while (true) {
                if (++attempt > limits.attempts) throw Failed{Error::LimitReached};
                seek(anchor);
                if (land(want)) break;
                // Containers without an index can land anywhere. Start earlier.
                anchor = checkedSub(anchor, backoff);
                backoff *= 2;
            }
            // Leading pictures of an open GOP need the keyframe before this one.
            if (decode(target, true, false, budget) == Search::Found) return;
        }
        throw Failed{Error::NoPicture};
    }
};

VideoReader::VideoReader(std::unique_ptr<State> state) : state_(std::move(state)) {}
VideoReader::VideoReader(VideoReader&&) noexcept = default;
VideoReader& VideoReader::operator=(VideoReader&&) noexcept = default;
VideoReader::~VideoReader() = default;

Result<VideoReader> VideoReader::open(const std::filesystem::path& path, int stream, std::stop_token stop,
                                      const ReadLimits& limits) {
    return guarded([&] {
        auto state = std::make_unique<State>();
        if (!state->packet || !state->frame) throw std::bad_alloc();
        state->limits = limits;
        state->guard.begin(std::move(stop), limits.open);
        state->file = openFile(path, state->guard);
        if (stream < 0 || static_cast<unsigned>(stream) >= state->file->nb_streams) throw Failed{Error::InvalidArgument};
        for (unsigned i = 0; i < state->file->nb_streams; ++i)
            if (static_cast<int>(i) != stream) state->file->streams[i]->discard = AVDISCARD_ALL;
        const AVStream& source = *state->file->streams[stream];
        if (describe(source).kind != StreamKind::Video) throw Failed{Error::InvalidArgument};
        const AVCodec* decoder = avcodec_find_decoder(source.codecpar->codec_id);
        if (!decoder) throw Failed{Error::UnsupportedMedia};
        state->stream = stream;
        state->timeBase = rational(source.time_base, Rational{1});
        state->codec.reset(avcodec_alloc_context3(decoder));
        if (!state->codec) throw std::bad_alloc();
        state->codec->max_pixels = limits.pixels;
        state->codec->pkt_timebase = source.time_base;
        state->codec->thread_count = 0; // one per core
        if (avcodec_parameters_to_context(state->codec.get(), source.codecpar) < 0 ||
            avcodec_open2(state->codec.get(), decoder, nullptr) < 0)
            throw Failed{Error::UnsupportedMedia};
        state->index();
        return VideoReader(std::move(state));
    });
}

std::size_t VideoReader::size() const { return state_->times.size(); }
Rational VideoReader::start() const { return Rational{state_->times.front()} * state_->timeBase; }
Rational VideoReader::end() const { return Rational{state_->end} * state_->timeBase; }
std::uint64_t VideoReader::decoded() const { return state_->decoded; }

std::optional<std::size_t> VideoReader::indexAt(const Rational& seconds) const {
    if (seconds < start() || seconds >= end()) return std::nullopt;
    return state_->map->at(floor(seconds / state_->timeBase));
}

Result<Picture> VideoReader::read(std::size_t index, std::stop_token stop) {
    State& state = *state_;
    if (index >= state.times.size()) return Error::NoPicture;
    return guarded([&] {
        state.guard.begin(std::move(stop), state.limits.request);
        state.guard.check();
        if (state.last != index) state.find(index);
        state.last = index;
        // A new reference to the same data, so the reader can move on.
        std::shared_ptr<AVFrame> held(av_frame_clone(state.frame.get()), [](AVFrame* f) { av_frame_free(&f); });
        if (!held) throw std::bad_alloc();
        Picture picture;
        picture.index = index;
        picture.time = Rational{state.times[index]} * state.timeBase;
        picture.width = held->width;
        picture.height = held->height;
        picture.format = text(av_get_pix_fmt_name(static_cast<AVPixelFormat>(held->format)));
        for (std::size_t i = 0; i < picture.planes.size(); ++i) {
            picture.planes[i] = held->data[i];
            picture.strides[i] = held->linesize[i];
        }
        picture.damaged = (held->flags & AV_FRAME_FLAG_CORRUPT) || held->decode_error_flags;
        picture.owner = std::move(held);
        return picture;
    });
}

} // namespace librestory
