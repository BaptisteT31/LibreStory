// SPDX-License-Identifier: GPL-3.0-only
#include "engine/media/media.hpp"

#include <algorithm>
#include <tuple>
#include <cmath>
#include <optional>
#include <thread>
#include <utility>

#include "engine/media/gpu.hpp"
#include "engine/media/still.hpp"

namespace librestory {

using namespace media;

namespace {

int rotation(const AVCodecParameters& parameters) {
    const auto* data = av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data,
                                               AV_PKT_DATA_DISPLAYMATRIX);
    if (!data || data->size < 9 * sizeof(std::int32_t)) return 0;
    const double angle = -av_display_rotation_get(reinterpret_cast<const std::int32_t*>(data->data));
    if (!std::isfinite(angle)) return 0;
    return ((static_cast<int>(std::lround(angle / 90)) % 4 + 4) % 4) * 90;
}

StreamInfo describe(AVFormatContext& file, int index) {
    AVStream& stream = *file.streams[index];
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
        info.frameRate = rational(av_guess_frame_rate(&file, &stream, nullptr), Rational{0});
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

StreamInfo describe(const Still& still) {
    StreamInfo info;
    info.kind = StreamKind::Video;
    info.codec = still.format();
    info.decodable = true;
    info.width = still.width();
    info.height = still.height();
    info.pixelFormat = "bgra";
    return info;
}

} // namespace

Result<MediaInfo> probe(const MediaFile& media, std::stop_token stop, const ReadLimits& limits) {
    return guarded([&] {
        Guard guard;
        guard.begin(std::move(stop), limits.open);
        if (const auto still = Still::open(media, limits)) return MediaInfo{still->format(), {describe(*still)}};
        const Format file = openFile(media, guard);
        MediaInfo info;
        info.container = text(file->iformat->name);
        for (unsigned i = 0; i < file->nb_streams; ++i) info.streams.push_back(describe(*file, static_cast<int>(i)));
        return info;
    });
}

std::pair<int, int> displaySize(const StreamInfo& stream) {
    const double aspect = static_cast<double>(stream.pixelAspect.num()) / static_cast<double>(stream.pixelAspect.den());
    std::pair size{static_cast<int>(std::clamp(stream.width * aspect + 0.5, 1.0, 1e6)), stream.height};
    if (stream.rotation % 180) std::swap(size.first, size.second);
    return size;
}

Result<MediaSource> inspect(const MediaFile& media, std::stop_token stop, const ReadLimits& limits) {
    const auto info = probe(media, stop, limits);
    if (!info) return info.error();
    MediaSource source;
    for (const auto& stream : info->streams) {
        if (stream.kind == StreamKind::Other) continue;
        const bool picture = stream.kind == StreamKind::Video;
        if (!stream.decodable || (picture ? source.pictures.size() + 1 >= mostPictures : source.others.size() + 1 >= mostSounds)) {
            ++source.skippedStreams;
            continue;
        }
        if (picture) {
            const auto reader = VideoReader::open(media, stream.index, stop, limits);
            if (!reader) return reader.error();
            const StreamExtent extent{stream.index, reader->start(), reader->end()};
            if (source.video) {
                source.pictures.push_back(extent);
                continue;
            }
            source.video = extent;
            source.frameRate = stream.frameRate;
            source.still = reader->still();
            std::tie(source.width, source.height) = displaySize(stream);
        } else {
            const auto reader = AudioReader::open(media, stream.index, stop, limits);
            if (!reader) return reader.error();
            const StreamExtent extent{stream.index, Rational{reader->start(), reader->rate()}, Rational{reader->end(), reader->rate()}};
            if (source.audio) source.others.push_back(extent);
            else source.audio = extent;
        }
    }
    if (!source.video && !source.audio) return Error::UnsupportedMedia;
    return source;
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
    StreamInfo info;
    Rational timeBase;
    std::vector<std::int64_t> times; // presentation order
    std::vector<Key> keys;           // presentation order
    std::int64_t end = 0;
    std::optional<FrameTimes> map;
    std::optional<std::size_t> last; // picture returned by the previous request
    std::uint64_t decoded = 0;
    std::unique_ptr<AVBufferRef, Release<AVBufferRef, av_buffer_unref>> device; // empty when the CPU decodes
    bool failing = false;
    ImageConverter converter;
    GpuConverter gpu;
    bool converted = false;
    std::optional<Still> still; // instead of all that

    static AVPixelFormat choose(AVCodecContext*, const AVPixelFormat* formats) {
        // FFmpeg asks again without the hardware format if the GPU refuses the stream.
        for (const auto* format = formats; *format != AV_PIX_FMT_NONE; ++format)
            if (*format == AV_PIX_FMT_D3D11) return *format;
        for (; *formats != AV_PIX_FMT_NONE; ++formats)
            if (!(av_pix_fmt_desc_get(*formats)->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *formats;
        return AV_PIX_FMT_NONE;
    }

    void start() {
        const AVStream& source = *file->streams[stream];
        const AVCodec* decoder = avcodec_find_decoder(source.codecpar->codec_id);
        if (!decoder) throw Failed{Error::UnsupportedMedia};
        codec.reset(avcodec_alloc_context3(decoder));
        if (!codec) throw std::bad_alloc();
        if (avcodec_parameters_to_context(codec.get(), source.codecpar) < 0) throw Failed{Error::UnsupportedMedia};
        codec->max_pixels = limits.pixels;
        // Otherwise FFmpeg leaves some of the columns that the stream hides at the left.
        codec->flags |= AV_CODEC_FLAG_UNALIGNED;
        codec->pkt_timebase = source.time_base;
        // Each frame thread delays the first picture after a jump by one more
        // picture, and does not help a GPU.
        codec->thread_count = device ? 1 : static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        if (device) {
            codec->hw_device_ctx = av_buffer_ref(device.get());
            if (!codec->hw_device_ctx) throw std::bad_alloc();
            codec->get_format = choose;
        }
        if (avcodec_open2(codec.get(), decoder, nullptr) < 0) throw Failed{Error::UnsupportedMedia};
    }

    // The current picture in memory that the CPU can read.
    std::shared_ptr<AVFrame> hold() {
        const auto shared = [](AVFrame* made) {
            if (!made) throw std::bad_alloc();
            return std::shared_ptr<AVFrame>(made, [](AVFrame* f) { av_frame_free(&f); });
        };
        if (frame->format != AV_PIX_FMT_D3D11) return shared(av_frame_clone(frame.get()));
        auto copy = shared(av_frame_alloc());
        if (std::exchange(failing, false) || av_hwframe_transfer_data(copy.get(), frame.get(), 0) < 0 ||
            av_frame_copy_props(copy.get(), frame.get()) < 0)
            throw Failed{Error::DecodeFailed};
        // The surface is larger than the picture. What the stream crops at the
        // left and top still has to be removed.
        copy->width = frame->width;
        copy->height = frame->height;
        if (av_frame_apply_cropping(copy.get(), AV_FRAME_CROP_UNALIGNED) < 0) throw Failed{Error::DecodeFailed};
        return copy;
    }

    // Finds a picture and uses it. If the GPU fails, does it again with the CPU.
    template <class Use>
    auto with(std::size_t index, std::stop_token stop, Use use) {
        if (index >= times.size()) throw Failed{Error::NoPicture};
        guard.begin(std::move(stop), limits.request);
        guard.check();
        const auto attempt = [&] {
            if (last != index) find(index);
            last = index;
            return use();
        };
        try {
            return attempt();
        } catch (const Failed& failed) {
            // A lost device, a driver error or a damaged stream. The CPU takes over
            // for good, because it also explains damage better.
            if (!device || failed.error != Error::DecodeFailed) throw;
            device.reset();
            last.reset();
            av_frame_unref(frame.get());
            start();
            return attempt();
        }
    }

    Picture describe(std::size_t index, std::shared_ptr<AVFrame> held) const {
        Picture picture;
        picture.index = index;
        picture.time = Rational{times[index]} * timeBase;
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
    }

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
        // Matroska may not say how long the last picture lasts. Assume the same as
        // the one before.
        if (duration <= 0 && times.size() > 1) duration = checkedSub(times.back(), times[times.size() - 2]);
        end = checkedAdd(times.back(), std::max<std::int64_t>(1, duration));
        const auto made = FrameTimes::make(times, end);
        if (!made) throw Failed{Error::UnsupportedMedia}; // two pictures at one time
        map = *made;
    }

    void seek(std::int64_t anchor) {
        if (!jump(*file, stream, anchor)) {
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

Result<VideoReader> VideoReader::open(const MediaFile& media, int stream, std::stop_token stop,
                                      const ReadLimits& limits, const Decoding& decoding) {
    return guarded([&] {
        auto state = std::make_unique<State>();
        if (!state->packet || !state->frame) throw std::bad_alloc();
        state->limits = limits;
        state->guard.begin(std::move(stop), limits.open);
        if ((state->still = Still::open(media, limits))) {
            if (stream != 0) throw Failed{Error::InvalidArgument};
            state->info = describe(*state->still);
            state->timeBase = Rational{1};
            state->times = {-stillSeconds};
            state->end = stillSeconds;
            return VideoReader(std::move(state));
        }
        state->file = openFile(media, state->guard);
        if (stream < 0 || static_cast<unsigned>(stream) >= state->file->nb_streams) throw Failed{Error::InvalidArgument};
        for (unsigned i = 0; i < state->file->nb_streams; ++i)
            if (static_cast<int>(i) != stream) state->file->streams[i]->discard = AVDISCARD_ALL;
        const AVStream& source = *state->file->streams[stream];
        state->info = describe(*state->file, stream);
        if (state->info.kind != StreamKind::Video) throw Failed{Error::InvalidArgument};
        state->stream = stream;
        state->timeBase = rational(source.time_base, Rational{1});
        if (decoding.hardware) {
            AVBufferRef* device = nullptr;
            const auto adapter = std::to_string(decoding.adapter);
            if (av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_D3D11VA, decoding.adapter < 0 ? nullptr : adapter.c_str(),
                                       nullptr, 0) >= 0)
                state->device.reset(device);
        }
        state->start();
        state->index();
        return VideoReader(std::move(state));
    });
}

const StreamInfo& VideoReader::info() const { return state_->info; }
std::size_t VideoReader::size() const { return state_->times.size(); }
Rational VideoReader::start() const { return Rational{state_->times.front()} * state_->timeBase; }
Rational VideoReader::end() const { return Rational{state_->end} * state_->timeBase; }
bool VideoReader::accelerated() const { return state_->frame->format == AV_PIX_FMT_D3D11; }
void VideoReader::failHardware() { state_->failing = true; }
std::uint64_t VideoReader::decoded() const { return state_->decoded; }

std::optional<std::size_t> VideoReader::indexAt(const Rational& seconds) const {
    if (seconds < start() || seconds >= end()) return std::nullopt;
    if (still()) return 0;
    return state_->map->at(floor(seconds / state_->timeBase));
}

bool VideoReader::still() const { return state_->still.has_value(); }
bool VideoReader::converted() const { return state_->converted; }

Result<Picture> VideoReader::read(std::size_t index, std::stop_token stop) {
    if (still()) return Error::UnsupportedMedia;
    return guarded([&] {
        return state_->with(index, std::move(stop), [&] { return state_->describe(index, state_->hold()); });
    });
}

Result<ImageConverter::View> VideoReader::show(std::size_t index, int maximumWidth, int maximumHeight, std::stop_token stop) {
    if (maximumWidth <= 0 || maximumHeight <= 0) return Error::InvalidArgument;
    State& state = *state_;
    return guarded([&] {
        if (state.still) {
            if (index != 0) throw Failed{Error::NoPicture};
            state.guard.begin(std::move(stop), state.limits.request);
            state.guard.check();
            return state.still->show(maximumWidth, maximumHeight);
        }
        return state.with(index, std::move(stop), [&] {
            state.converted = false;
            const AVFrame& frame = *state.frame;
            if (frame.format == AV_PIX_FMT_D3D11 && !state.failing) {
                const Size size = fit({frame.width - static_cast<int>(frame.crop_left), frame.height - static_cast<int>(frame.crop_top)},
                                      state.info, {maximumWidth, maximumHeight});
                if (const auto* pixels = state.gpu.convert(frame, state.info, size)) {
                    state.converted = true;
                    const bool turned = state.info.rotation % 180;
                    return ImageConverter::View{turned ? size.height : size.width, turned ? size.width : size.height, pixels};
                }
            }
            const auto seen = state.converter.view(state.describe(index, state.hold()), state.info, maximumWidth, maximumHeight);
            if (!seen) throw Failed{seen.error()};
            return *seen;
        });
    });
}

} // namespace librestory
