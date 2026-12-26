// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <tuple>

#include "core/plan/plan.hpp"
#include "engine/audio/denoiser.hpp"
#include "engine/audio/equalizer.hpp"
#include "engine/audio/ducker.hpp"
#include "engine/audio/leveler.hpp"
#include "engine/audio/low_cut.hpp"
#include "engine/audio/reverb.hpp"
#include "engine/audio/stretcher.hpp"
#include "engine/media/media.hpp"

namespace librestory {

// Where the mixer reads one stream. AudioReader explains the values.
class SoundSource {
public:
    virtual ~SoundSource() = default;
    virtual int rate() const = 0;
    virtual std::int64_t start() const = 0;
    virtual std::int64_t end() const = 0;
    virtual Result<AudioBlock> read(std::int64_t first, int count, std::stop_token) = 0;
};

// Adapts AudioReader, or the reader of another process with the same functions.
template <class Reader>
class SoundOf : public SoundSource {
public:
    explicit SoundOf(Reader reader) : reader_(std::move(reader)) {}
    int rate() const override { return reader_.rate(); }
    std::int64_t start() const override { return reader_.start(); }
    std::int64_t end() const override { return reader_.end(); }
    Result<AudioBlock> read(std::int64_t first, int count, std::stop_token stop) override {
        return reader_.read(first, count, stop);
    }

private:
    Reader reader_;
};

// Mixes the sound clips of a sequence to stereo at its sample rate. A sample
// depends only on its position, never on how the requests were cut, so playback
// and export give the same sound. One mixer serves one thread at a time.
// A crossfade keeps the power of the sound, not its sum.
// A sound that is cut off at a loud moment would click, so it starts and stops within
// 5 ms at a cut. It does not where the next clip goes on in the file with the same
// settings, where the file itself begins or ends, and in a fade or crossfade.
class Mixer {
public:
    using Open = std::function<Result<std::unique_ptr<SoundSource>>(const std::filesystem::path&, int stream, std::stop_token)>;
    using Paths = std::map<AssetId, std::filesystem::path>; // no entry or an empty path is silent

    // Reads inside this process unless told otherwise.
    explicit Mixer(Open open = {});
    // Readers of files that are still used stay open.
    void load(std::shared_ptr<const Sequence>, Paths);
    // Opens what plays first from a sample on, because opening a long file can
    // take longer than the queued sound lasts.
    void prepare(std::int64_t first, std::stop_token = {});
    // Interleaved, never above full scale, which is 1. Starts at sample 0 of the
    // sequence. Around a louder peak both channels are lowered smoothly, from up to
    // 20 ms before it until 20 ms after it. Everything else keeps its exact value.
    Result<std::vector<float>> read(std::int64_t first, int count, std::stop_token = {});
    // Multiplies the whole mix, before the limit. 1 leaves it as it is.
    void setGain(double gain) { gain_ = gain; }
    // Lowest factor that the last read() applied to stay below full scale. 1 is none.
    double reduction() const { return reduction_; }
    // Files that could not be opened or read. Their clips are silent.
    const std::set<std::filesystem::path>& failed() const { return failed_; }

private:
    static constexpr std::size_t openSources = 16;
    struct Source {
        TrackId track; // clips of one file on two tracks would fight over one reader
        bool side;     // and so would both clips of a crossfade
        std::filesystem::path file;
        int stream;
        std::unique_ptr<SoundSource> reader;
        std::int64_t first = 0;     // of the kept samples
        std::vector<float> samples; // stereo, the end of the previous request
        using Parts = std::map<std::int64_t, std::vector<float>>; // of a fifth of a second
        Denoiser::Floors floors = {};
        Parts quiet = {}; // with less noise
        std::int64_t quietFor = 0; // decibels
        // Behind less noise, the low cut and the tone. An even level needs them twice.
        Parts treated = {};
        Leveler::Powers powers = {}; // of the same
        std::tuple<std::int64_t, std::int64_t, Tone> treatedFor = {}; // these three effects
        // At another speed with the same pitch, behind the effects, by block of a Stretcher.
        std::map<std::int64_t, std::vector<float>> stretched = {};
        std::tuple<Rational, Stretcher::Ramp, std::int64_t, Rational, Rational, std::int64_t, Tone> stretchedFor = {}; // speed and effects
    };
    Source* open(TrackId, bool side, const Asset&, const std::filesystem::path&, std::stop_token);
    const float* window(Source&, std::int64_t first, std::int64_t last, std::stop_token);
    struct Bus {
        std::int64_t first = 0;
        std::vector<float> samples; // stereo, before the limit, around the last request
    };
    // What a bus holds: everything, only what lowers other clips, or only what is in one space.
    enum class Part { All, Others, Inside };
    std::optional<Error> fill(Bus&, Range samples, Part, Space, std::stop_token);
    // Samples [first, last) of the file with the effects of a clip, or without a copy if it has none.
    const float* affected(Source&, const Levels&, std::int64_t first, std::int64_t last, std::vector<float>& changed, std::stop_token);
    void mix(const Layer&, Range samples, std::int64_t first, std::vector<float>& out, std::stop_token);

    Open open_;
    std::shared_ptr<const Sequence> sequence_;
    Paths paths_;
    std::set<std::filesystem::path> failed_;
    std::list<Source> sources_; // most recent first
    std::map<int, Denoiser> denoisers_; // by sample rate
    std::map<int, Equalizer> equalizers_; // the same
    std::map<std::pair<int, std::int64_t>, LowCut> cuts_; // by sample rate and frequency
    Bus sum_;
    // Only if a clip goes lower under the others. They are mixed about a second ahead.
    // ponytail: parts of one file on one track of which only some go lower share one
    // reader, which then jumps between two places. The window changes all parts at once.
    bool ducks_ = false;
    Bus others_;
    std::int64_t lowFirst_ = 0;
    std::vector<double> low_; // from Ducker, for the samples that are being mixed
    // What is heard in each space. It sounds on after a clip, and never from a part that was cut out.
    std::map<Space, Bus> inside_;
    std::map<Room, Reverb> reverbs_; // at the rate of the sequence
    std::int64_t far_ = 0;           // how much earlier a sound still comes back, 0 without a space
    double gain_ = 1;
    double reduction_ = 1;
};

} // namespace librestory
