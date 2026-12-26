// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/runtime/byte_source.hpp"
#include "core/runtime/recycled.hpp"
#include "core/time/time.hpp"

// Reads local media files. Every call is bounded and returns a typed error.
// Decoding runs inside the calling process. The editor uses workers/media, which
// calls this from a process that may crash.
namespace librestory {

enum class StreamKind { Video, Audio, Other };

struct StreamInfo {
    int index = 0; // position in the file
    StreamKind kind = StreamKind::Other;
    std::string codec;
    bool decodable = false;
    Rational timeBase{1};

    // Video. Size is as stored, before rotation and pixel aspect.
    int width = 0;
    int height = 0;
    Rational frameRate{0}; // nominal, 0 if unknown
    Rational pixelAspect{1};
    int rotation = 0; // clockwise degrees to display upright: 0, 90, 180 or 270
    std::string pixelFormat;
    std::string primaries, transfer, matrix, range; // "unknown" if not declared

    // Audio
    int sampleRate = 0;
    int channels = 0;
};

// Of a whole picture, upright and with square pixels.
std::pair<int, int> displaySize(const StreamInfo&);

struct MediaInfo {
    std::string container;
    std::vector<StreamInfo> streams;
};

struct ReadLimits {
    std::chrono::milliseconds open{30000};   // header analysis, or indexing one stream
    std::chrono::milliseconds request{5000}; // one picture
    int attempts = 4;                        // container seeks for one picture
    int pictures = 1200;                     // decoded for one picture
    std::int64_t pixels = std::int64_t{1} << 27;
};

// Extent of one stream in seconds, measured by reading its packets.
struct StreamExtent {
    int stream = 0;
    Rational start;
    Rational end;
};

// A file by its path. If its bytes are given, they are used instead and the path
// is only a name.
struct MediaFile {
    template <class T>
        requires std::is_convertible_v<T, std::filesystem::path>
    MediaFile(T&& name, std::shared_ptr<ByteSource> open = nullptr) : path(std::forward<T>(name)), bytes(std::move(open)) {}
    std::filesystem::path path;
    std::shared_ptr<ByteSource> bytes;
};

// What an import needs. The size and the frame rate are those of the first picture.
struct MediaSource {
    std::optional<StreamExtent> video;  // the first one
    std::vector<StreamExtent> pictures; // more of them, for example a camera apart from the screen
    std::optional<StreamExtent> audio;  // the first one
    std::vector<StreamExtent> others;   // more sounds, for example a microphone apart from a game
    Rational frameRate{0};
    int width = 0; // of the picture as displayed, upright and with square pixels
    int height = 0;
    bool still = false; // a PNG or JPEG file. Its picture lasts for a day before and after 0
    int skippedStreams = 0; // that cannot be read or are too many
};

inline constexpr std::int64_t stillSeconds = 86400;
inline constexpr std::size_t mostSounds = 8, mostPictures = 4; // of one file

Result<MediaSource> inspect(const MediaFile&, std::stop_token = {}, const ReadLimits& = {});
Result<MediaInfo> probe(const MediaFile&, std::stop_token = {}, const ReadLimits& = {});

// Immutable decoded picture. The planes stay valid as long as the picture.
struct Picture {
    std::size_t index = 0;
    Rational time; // first moment it is shown, in seconds of the source
    int width = 0;
    int height = 0;
    std::string format; // FFmpeg name, such as yuv420p
    std::array<const std::uint8_t*, 4> planes{};
    std::array<int, 4> strides{};
    // The decoder reported missing data. Most codecs carry no checksum, so a file
    // with changed bytes can also give a wrong picture that is not marked.
    bool damaged = false;
    std::shared_ptr<const void> owner;
};

// Upright picture with square pixels, one 0xffRRGGBB value per pixel.
using Pixels = std::vector<std::uint32_t, Recycled<std::uint32_t>>;
struct Image {
    int width = 0;
    int height = 0;
    Pixels pixels;
    // The top byte of each pixel is its opacity. The colors are not multiplied by it.
    bool transparent = false;
    // The display size of the source, which can be larger. Zero if it was not asked for.
    int fullWidth = 0;
    int fullHeight = 0;
};

// Fits a picture into a box without enlarging it. The stream gives rotation and
// pixel aspect. Colors use the matrix and range of the picture.
// HDR pictures (PQ and HLG) get the colors of a usual screen.
// ponytail: no other conversion of primaries, so SDR in BT.2020 looks a little paler.
Result<Image> toImage(const Picture&, const StreamInfo&, int maximumWidth, int maximumHeight);

// The same, but keeps the scaler for the next picture, because starting its
// threads takes longer than using them. Keep one for each stream and size. Never
// make it thread_local: on Windows, a thread cannot wait for others while it ends.
class ImageConverter {
public:
    ImageConverter();
    ImageConverter(ImageConverter&&) noexcept;
    ImageConverter& operator=(ImageConverter&&) noexcept;
    ~ImageConverter();
    Result<Image> operator()(const Picture&, const StreamInfo&, int maximumWidth, int maximumHeight);
    // The same without another copy. The pixels are valid until the next call.
    struct View {
        int width, height;
        const std::uint32_t* pixels;
        bool transparent = false; // see Image
    };
    Result<View> view(const Picture&, const StreamInfo&, int maximumWidth, int maximumHeight);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Which processor decodes pictures. The pictures are the same.
struct Decoding {
    bool hardware = false; // D3D11VA if the device and the format allow it, else the CPU
    int adapter = -1;      // DXGI adapter number, or the default one
};

// Returns the exact picture for a time, or an error. It never returns a
// neighbor. One reader serves one thread at a time.
class VideoReader {
public:
    // Reads the timestamps of the whole stream once, without decoding.
    static Result<VideoReader> open(const MediaFile&, int stream, std::stop_token = {},
                                    const ReadLimits& = {}, const Decoding& = {});
    VideoReader(VideoReader&&) noexcept;
    VideoReader& operator=(VideoReader&&) noexcept;
    ~VideoReader();

    const StreamInfo& info() const;
    std::size_t size() const;
    // Half-open range of the stream in seconds. The start may be negative.
    Rational start() const;
    Rational end() const;
    // Picture shown at a moment, or nothing outside the range.
    std::optional<std::size_t> indexAt(const Rational& seconds) const;
    // Not for a still picture, which has only show().
    Result<Picture> read(std::size_t index, std::stop_token = {});
    // The same picture, ready to be drawn: read() and ImageConverter in one step.
    // If the GPU decoded it, the GPU also converts it, which saves the copy of the
    // whole picture. The pixels are valid until the next call.
    Result<ImageConverter::View> show(std::size_t index, int maximumWidth, int maximumHeight, std::stop_token = {});
    bool still() const; // see MediaSource
    // True if the GPU converted the last picture of show().
    bool converted() const;
    // True if the last picture was decoded by the GPU.
    bool accelerated() const;
    // Makes the next hardware decode fail, for tests.
    void failHardware();
    // Pictures decoded since open(), for tests and diagnostics.
    std::uint64_t decoded() const;

private:
    struct State;
    explicit VideoReader(std::unique_ptr<State>);
    std::unique_ptr<State> state_;
};

struct AudioBlock {
    std::int64_t first = 0;
    int channels = 0;
    std::vector<float> samples; // interleaved, full scale is 1
    bool damaged = false;       // some packets did not decode and are silent
};

// Returns exact samples at the rate of the source. Sample n belongs to the
// moment n / rate of the source, so a stream can start before or after zero.
// Encoder priming and padding are outside the stream. One reader serves one
// thread at a time.
class AudioReader {
public:
    // Reads every packet once. Codecs with packets of unknown length, such as
    // Vorbis, are also decoded once to count their samples.
    static Result<AudioReader> open(const MediaFile&, int stream, std::stop_token = {},
                                    const ReadLimits& = {});
    AudioReader(AudioReader&&) noexcept;
    AudioReader& operator=(AudioReader&&) noexcept;
    ~AudioReader();

    int rate() const;
    int channels() const;
    std::int64_t start() const;
    std::int64_t end() const;
    // At most one minute per call. A gap between packets is silent.
    Result<AudioBlock> read(std::int64_t first, int count, std::stop_token = {});

private:
    struct State;
    explicit AudioReader(std::unique_ptr<State>);
    std::unique_ptr<State> state_;
};

} // namespace librestory
