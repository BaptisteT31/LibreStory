// SPDX-License-Identifier: GPL-3.0-only
#include "engine/audio/mixer.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <numbers>
#include <stdexcept>
#include <utility>

#include "engine/audio/loudness.hpp"

namespace librestory {
namespace {

constexpr ReadLimits limits{.open = std::chrono::minutes{30}};

constexpr std::int64_t unknown = std::int64_t{-1} << 60; // place of samples that could not all be read

// Windowed sinc: 24 zero crossings on each side, Kaiser window for about 90 dB.
constexpr int lobes = 24;
constexpr int steps = 1024; // table entries per zero crossing

const std::vector<double>& kernel() {
    static const auto table = [] {
        std::vector<double> values(lobes * steps + 2); // the last one allows interpolation
        constexpr double beta = 9;
        for (int i = 0; i < lobes * steps; ++i) {
            const double x = static_cast<double>(i) / steps, edge = x / lobes;
            const double sinc = i % steps ? std::sin(std::numbers::pi * x) / (std::numbers::pi * x) : i == 0;
            values[static_cast<std::size_t>(i)] =
                sinc * std::cyl_bessel_i(0., beta * std::sqrt(1 - edge * edge)) / std::cyl_bessel_i(0., beta);
        }
        return values;
    }();
    return table;
}

std::int64_t boundary(std::int64_t frame, const Sequence& sequence) {
    const auto sample = sampleBoundary(frame, sequence.rate, sequence.sampleRate);
    if (!sample) throw std::overflow_error("sample");
    return *sample;
}

double real(const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); }

// Whether one clip goes on where the one before it stops, in the sequence and in the file,
// so that nobody can hear the cut.
bool goesOn(const Sequence& sequence, const Clip& before, const Clip& clip) {
    if (before.frames.end != clip.frames.start || before.asset != clip.asset || before.reversed != clip.reversed) return false;
    // A sound with its pitch kept is put together anew for each speed.
    if ((before.levels.keepPitch || (before.ramp == Rational{0} && clip.ramp == Rational{0})) && (endSpeed(before) != clip.speed || before.ramp != clip.ramp)) return false;
    if (before.levels.fadeOut || clip.levels.fadeIn) return false;
    Levels one = before.levels, other = clip.levels;
    one.fadeIn = one.crossfade = other.fadeOut = other.crossfade = 0;
    if (one != other) return false;
    const auto end = [&](const Clip& c) { return c.sourceIn + sourceSpan(sequence, c, c.frames.end - c.frames.start); };
    return clip.reversed ? before.sourceIn == end(clip) : clip.sourceIn == end(before);
}

// Whether the sound of a clip needs a soft start and a soft end.
struct Edges {
    bool start, end;
};

Edges softEdges(const Sequence& sequence, TrackId id, ClipId wanted) {
    const auto track = std::ranges::find_if(sequence.tracks, [&](const auto& t) { return t->id == id; });
    const auto& clips = (*track)->clips;
    const auto clip = std::ranges::find_if(clips, [&](const Clip& c) { return c.id == wanted; });
    const auto joined = [&](const Clip& one, const Clip& next) { return (next.levels.crossfade && crossfade(sequence, &one, next)) || goesOn(sequence, one, next); };
    const Asset& asset = sequence.assets.at(clip->asset);
    // Where the file itself begins or ends, nothing was cut. The attack of a sound effect
    // often is its first sample.
    const bool below = clip->sourceIn > asset.start, above = clip->sourceIn + sourceSpan(sequence, *clip, clip->frames.end - clip->frames.start) < asset.end;
    Edges edges{clip->reversed ? above : below, clip->reversed ? below : above};
    if (clip->levels.fadeIn || (clip != clips.begin() && joined(*std::prev(clip), *clip))) edges.start = false;
    if (clip->levels.fadeOut || (std::next(clip) != clips.end() && joined(*clip, *std::next(clip)))) edges.end = false;
    return edges;
}

} // namespace

Mixer::Mixer(Open open) : open_(std::move(open)) {
    if (!open_)
        open_ = [](const std::filesystem::path& file, int stream, std::stop_token stop) -> Result<std::unique_ptr<SoundSource>> {
            auto reader = AudioReader::open(file, stream, stop, limits);
            if (!reader) return reader.error();
            return std::unique_ptr<SoundSource>(std::make_unique<SoundOf<AudioReader>>(std::move(reader).value()));
        };
}

void Mixer::load(std::shared_ptr<const Sequence> sequence, Paths paths) {
    sequence_ = std::move(sequence);
    paths_ = std::move(paths);
    failed_.clear();
    sum_ = others_ = {};
    ducks_ = sequence_ && std::ranges::any_of(sequence_->tracks, [](const auto& track) {
        return std::ranges::any_of(track->clips, [](const Clip& clip) { return clip.levels.under != 0; });
    });
    inside_.clear();
    reverbs_.clear();
    if (sequence_)
        for (const auto& track : sequence_->tracks)
            for (const Clip& clip : track->clips)
                if (const Space& space = clip.levels.space; space != Space{}) {
                    inside_.try_emplace(space);
                    reverbs_.try_emplace(space.room, sequence_->sampleRate, space.room);
                }
    far_ = inside_.empty() ? 0 : Reverb::reach(sequence_->sampleRate);
    sources_.remove_if([&](const Source& source) {
        return std::none_of(paths_.begin(), paths_.end(), [&](const auto& entry) { return entry.second == source.file; });
    });
}

Mixer::Source* Mixer::open(TrackId track, bool side, const Asset& asset, const std::filesystem::path& file, std::stop_token stop) {
    const auto found = std::find_if(sources_.begin(), sources_.end(), [&](const Source& s) {
        return s.track == track && s.side == side && s.file == file && s.stream == asset.stream;
    });
    if (found != sources_.end()) {
        sources_.splice(sources_.begin(), sources_, found);
        return &sources_.front();
    }
    if (failed_.contains(file)) return nullptr;
    auto reader = open_(file, asset.stream, stop);
    if (!reader) {
        if (!stop.stop_requested()) failed_.insert(file);
        return nullptr;
    }
    sources_.push_front({track, side, file, asset.stream, std::move(reader).value(), 0, {}});
    if (sources_.size() > openSources) sources_.pop_back();
    return &sources_.front();
}

void Mixer::prepare(std::int64_t first, std::stop_token stop) {
    if (!sequence_) return;
    first -= far_;
    struct Use {
        const Clip* clip;
        TrackId track;
        bool side; // as in Plan
    };
    std::vector<Use> next;
    for (const auto& track : sequence_->tracks) {
        if (track->kind != TrackKind::Audio || !active(*sequence_, *track)) continue;
        const Clip* before = nullptr;
        bool side = false;
        for (const auto& clip : track->clips) {
            const std::int64_t cross = clip.levels.crossfade ? crossfade(*sequence_, before, clip) : 0;
            if (cross) {
                // The clip that leaves goes on after its end.
                const auto left = sampleBoundary(clip.frames.start + cross, sequence_->rate, sequence_->sampleRate);
                if (left && *left > first) next.push_back({before, track->id, side});
                side = !side;
            }
            const auto end = sampleBoundary(clip.frames.end, sequence_->rate, sequence_->sampleRate);
            if (end && *end > first) next.push_back({&clip, track->id, side});
            before = &clip;
        }
    }
    std::stable_sort(next.begin(), next.end(), [](const Use& a, const Use& b) { return a.clip->frames.start < b.clip->frames.start; });
    std::set<std::tuple<TrackId, bool, std::filesystem::path, int>> opened;
    for (const auto& [clip, track, side] : next) {
        if (stop.stop_requested()) return;
        const Asset& asset = sequence_->assets.at(clip->asset);
        const auto path = paths_.find(clip->asset);
        if (path == paths_.end() || path->second.empty()) continue;
        if (!opened.emplace(track, side, path->second, asset.stream).second) continue;
        if (opened.size() > openSources) return;
        open(track, side, asset, path->second, stop);
    }
}

// Stereo samples [first, last) of a source, silent outside the stream. Requests
// overlap by the length of the filter, and the overlap is not decoded again.
const float* Mixer::window(Source& source, std::int64_t first, std::int64_t last, std::stop_token stop) {
    const std::int64_t end = source.first + static_cast<std::int64_t>(source.samples.size() / 2);
    if (first >= source.first && last <= end) return source.samples.data() + (first - source.first) * 2;
    std::vector<float> samples(static_cast<std::size_t>(last - first) * 2);
    std::int64_t at = first;
    if (first >= source.first && first < end) {
        std::copy(source.samples.begin() + (first - source.first) * 2, source.samples.end(), samples.begin());
        at = end;
    }
    const std::int64_t from = std::max(at, source.reader->start()), to = std::min(last, source.reader->end());
    bool complete = true;
    for (std::int64_t position = from; position < to;) {
        const auto count = std::min<std::int64_t>(to - position, source.reader->rate() * 10LL);
        const auto block = source.reader->read(position, static_cast<int>(count), stop);
        if (!block) {
            if (!stop.stop_requested()) failed_.insert(source.file);
            complete = false;
            break;
        }
        for (int c = 0; c < block->channels; ++c) {
            const auto [left, right] = stereoWeights(c, block->channels);
            if (left == 0 && right == 0) continue;
            for (std::int64_t i = 0; i < count; ++i) {
                const float value = block->samples[static_cast<std::size_t>(i * block->channels + c)];
                float* out = samples.data() + (position - first + i) * 2;
                out[0] += static_cast<float>(left) * value;
                out[1] += static_cast<float>(right) * value;
            }
        }
        position += count;
    }
    source.first = first;
    source.samples = std::move(samples);
    if (!complete) source.first = unknown; // silent this time, but not remembered as silence
    return source.samples.data();
}

// The effects see the file, not the clip, so a cut inside a shot stays inaudible.
const float* Mixer::affected(Source& source, const Levels& levels, std::int64_t low, std::int64_t high, std::vector<float>& changed, std::stop_token stop) {
    const int rate = source.reader->rate();
    const LowCut* filter = nullptr;
    if (levels.lowCut) filter = &cuts_.try_emplace({rate, levels.lowCut}, rate, static_cast<int>(levels.lowCut)).first->second;
    const Denoiser* quieter = nullptr;
    const std::int64_t part = rate / 5;
    if (levels.denoise) quieter = &denoisers_.try_emplace(rate, rate).first->second;
    const Equalizer* equal = nullptr;
    if (levels.tone != Tone{}) equal = &equalizers_.try_emplace(rate, rate).first->second;
    const Leveler leveler(rate);
    const std::int64_t more = levels.even == Rational{0} ? 0 : leveler.reach();
    const std::int64_t extra = (filter ? filter->reach() : 0) + (equal ? equal->reach() : 0);
    const bool treats = filter || equal || quieter;
    const std::int64_t all = more + extra + (treats ? part : 0) + (quieter ? quieter->reach() + part : 0);
    // Everything at once, so that the reader only goes forward.
    const float* input = window(source, low - all, high + all, stop) + all * 2;
    if (!all) return input;
    if (std::exchange(source.quietFor, levels.denoise) != levels.denoise || source.quiet.size() > 64) source.quiet.clear();
    if (source.floors.size() > 256) source.floors.clear();
    const std::tuple wanted{levels.lowCut, levels.denoise, levels.tone};
    if (std::exchange(source.treatedFor, wanted) != wanted) {
        source.treated.clear();
        source.powers.clear();
    }
    if (source.treated.size() > 64) source.treated.clear();
    if (source.powers.size() > 256) source.powers.clear();

    const auto raw = [&](std::int64_t from) { return input + (from - low) * 2; };
    // From whole parts, which are made only once.
    const auto joined = [&](Source::Parts& parts, std::int64_t from, std::int64_t to, const auto& make) {
        std::vector<float> sound;
        sound.reserve(static_cast<std::size_t>(to - from) * 2);
        for (std::int64_t at = from; at < to;) {
            const std::int64_t index = floor(Rational{at} / Rational{part}), start = index * part, end = std::min(start + part, to);
            auto found = parts.find(index);
            if (found == parts.end()) found = parts.emplace(index, make(start)).first;
            sound.insert(sound.end(), found->second.begin() + (at - start) * 2, found->second.begin() + (end - start) * 2);
            at = end;
        }
        return sound;
    };
    const auto treat = [&](std::int64_t start) {
        const std::int64_t from = start - extra, to = start + part + extra;
        std::vector<float> sound = quieter ? joined(source.quiet, from, to, [&](std::int64_t first) {
            return quieter->apply(raw(first - quieter->reach()), first, part, static_cast<double>(levels.denoise), source.floors);
        }) : std::vector<float>(raw(from), raw(to));
        const std::int64_t beside = equal ? equal->reach() : 0;
        if (filter) sound = filter->apply(sound.data(), start - beside, part + 2 * beside);
        if (equal) sound = equal->apply(sound.data(), start, part, levels.tone);
        return sound;
    };
    const auto heard = [&](std::int64_t from, std::int64_t to) {
        return treats ? joined(source.treated, from, to, treat) : std::vector<float>(raw(from), raw(to));
    };
    changed = heard(low, high);
    if (more) {
        const auto real = [](const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); };
        const auto gains = leveler.gains(low, high - low, real(levels.even), real(levels.usual), source.powers, heard);
        for (std::size_t i = 0; i < changed.size(); ++i) changed[i] = static_cast<float>(static_cast<double>(changed[i]) * gains[i / 2]);
    }
    if (source.first == unknown) { // the read was not complete
        source.powers.clear();
        source.floors.clear();
        source.quiet.clear();
        source.treated.clear();
    }
    return changed.data();
}

void Mixer::mix(const Layer& layer, Range samples, std::int64_t first, std::vector<float>& out, std::stop_token stop) {
    const Clip& clip = layer.clip;
    const Asset& asset = sequence_->assets.at(clip.asset);
    const auto path = paths_.find(clip.asset);
    if (path == paths_.end() || path->second.empty()) return;
    Source* source = open(layer.track, layer.side, asset, path->second, stop);
    if (!source) return;

    // Exact source position of the first sample, then a constant step. Positions
    // come from the time of the clip, so a cut inside a shot is not audible.
    const Rational hz{sequence_->sampleRate}, rate{source->reader->rate()};
    const Rational into = clip.reversed ? Rational{clip.frames.end} / sequence_->rate - Rational{samples.start + 1} / hz
                                        : Rational{samples.start} / hz - Rational{clip.frames.start} / sequence_->rate;
    // With the same pitch, positions are those in the stretched file.
    const bool ramped = clip.ramp != Rational{0};
    const Rational fastest = std::max(clip.speed, endSpeed(clip));
    const bool stretch = clip.levels.keepPitch && (ramped || clip.speed != Rational{1}) && fastest <= Rational{10}; // beyond, nothing can be understood
    // The speed where the used part of the file begins, and what a frame adds to it.
    const Rational slow = clip.reversed ? endSpeed(clip) : clip.speed, gain = clip.reversed ? Rational{0} - clip.ramp : clip.ramp;
    Rational start, step = stretch ? rate / hz : clip.speed * rate / hz;
    Stretcher::Ramp ramp;
    if (!ramped) {
        start = stretch ? (clip.sourceIn / clip.speed + into) * rate : (clip.sourceIn + into * clip.speed) * rate;
    } else if (stretch) {
        const Rational moving = slow / gain / sequence_->rate; // seconds since it stood still
        start = (moving + into) * rate;
        ramp.gain = real(gain) * real(sequence_->rate);
        // Rounded far below a sample, so that both parts of a cut clip have the very same one.
        constexpr double grain = 1 << 24;
        ramp.still = std::round((real(clip.sourceIn) - ramp.gain * real(moving) * real(moving) / 2) * grain) / grain;
    }
    const bool bent = ramped && !stretch;
    // The position of a sample in the file, from its place in the sequence alone.
    const double perFrame = real(hz / sequence_->rate), fileRate = real(rate), from = real(clip.sourceIn), lowest = real(slow), more = real(gain);
    const auto frames = [&](std::int64_t sample) {
        const double inside = clip.reversed ? static_cast<double>(clip.frames.end) - static_cast<double>(sample + 1) / perFrame
                                            : static_cast<double>(sample) / perFrame - static_cast<double>(clip.frames.start);
        return std::max(0., inside); // a boundary is up to half a sample early
    };
    const auto place = [&](std::int64_t sample) {
        const double count = frames(sample);
        return (from + count * (lowest + more * count / 2) / real(sequence_->rate)) * fileRate;
    };
    const std::int64_t whole = floor(step);
    const Rational part = step - Rational{whole};

    double cutoff = std::min(1., 1 / real(bent ? fastest * rate / hz : step));
    const auto reach = static_cast<std::int64_t>(std::ceil(lobes / cutoff)) + 1;
    const std::int64_t length = samples.end - samples.start;
    const std::int64_t begin = bent ? static_cast<std::int64_t>(std::floor(place(samples.start))) : floor(start);
    const std::int64_t far = bent ? static_cast<std::int64_t>(std::floor(place(samples.end - 1)))
                                  : floor(clip.reversed ? start - step * Rational{length - 1} : start + step * Rational{length - 1});
    const std::int64_t low = checkedSub(std::min(begin, far), reach);
    const std::int64_t high = checkedAdd(std::max(begin, far), reach + 2);
    if (high - low > rate.num() * 60) throw std::overflow_error("speed");
    std::vector<float> changed;
    const float* input = nullptr;
    if (!stretch) {
        input = affected(*source, clip.levels, low, high, changed, stop);
    } else {
        const Stretcher stretcher = ramped ? Stretcher(source->reader->rate(), ramp) : Stretcher(source->reader->rate(), clip.speed);
        const std::tuple wanted{ramped ? Rational{0} : clip.speed, ramp, clip.levels.lowCut, clip.levels.even, clip.levels.usual, clip.levels.denoise, clip.levels.tone};
        if (source->stretchedFor != wanted || source->stretched.size() > 8) source->stretched.clear();
        source->stretchedFor = wanted;
        for (std::int64_t at = low; at < high;) {
            const std::int64_t each = stretcher.length(), block = floor(Rational{at} / Rational{each});
            auto found = source->stretched.find(block);
            if (found == source->stretched.end()) {
                const auto [head, tail] = stretcher.needs(block);
                std::vector<float> heard;
                const float* file = affected(*source, clip.levels, head, tail, heard, stop);
                if (file != heard.data()) heard.assign(file, file + (tail - head) * 2);
                found = source->stretched.emplace(block, stretcher.block(block, heard)).first;
            }
            const std::int64_t end = std::min(high, (block + 1) * each);
            changed.insert(changed.end(), found->second.begin() + (at - block * each) * 2, found->second.begin() + (end - block * each) * 2);
            if (source->first == unknown) source->stretched.clear(); // the read was not complete
            at = end;
        }
        input = changed.data();
    }

    const auto& table = kernel();
    // Position as a whole sample and a fraction with one denominator for all.
    const Rational offset = start - Rational{floor(start)};
    const Rational unit = Rational{1, offset.den()} * Rational{1, part.den()};
    const std::int64_t denominator = unit.den();
    const std::int64_t advance = floor(part * Rational{denominator});
    std::int64_t at = floor(start), fraction = floor(offset * Rational{denominator});
    const double frame = static_cast<double>(sequence_->rate.num()) / static_cast<double>(sequence_->rate.den()) / sequence_->sampleRate;
    const double volume = static_cast<double>(clip.levels.volume.num()) / static_cast<double>(clip.levels.volume.den());
    // A balance only takes away, so it cannot make a sound too loud.
    const double balance = static_cast<double>(clip.levels.balance.num()) / static_cast<double>(clip.levels.balance.den());
    const double toLeft = std::min(1., 1 - balance), toRight = std::min(1., 1 + balance);
    const auto line = volumeLine(clip);
    const Edges soft = softEdges(*sequence_, layer.track, clip.id);
    const std::int64_t starts = boundary(clip.frames.start, *sequence_), ends = boundary(clip.frames.end, *sequence_);
    const double turned = 5e-3 * sequence_->sampleRate; // samples of a soft edge
    const auto softly = [&](std::int64_t samplesInside) {
        const double share = (static_cast<double>(samplesInside) + .5) / turned;
        return share < 1 ? std::pow(std::sin(share * std::numbers::pi / 2), 2) : 1;
    };
    float* output = out.data() + (samples.start - first) * 2;
    for (std::int64_t n = 0; n < length; ++n, output += 2) {
        // From the position in the sequence, so that it does not depend on the request.
        const double moment = static_cast<double>(samples.start + n) * frame - static_cast<double>(clip.frames.start);
        double shift = static_cast<double>(fraction) / static_cast<double>(denominator);
        if (bent) {
            const std::int64_t sample = samples.start + n;
            const double here = place(sample);
            at = static_cast<std::int64_t>(std::floor(here));
            shift = here - std::floor(here);
            cutoff = std::min(1., perFrame * real(sequence_->rate) / fileRate / (lowest + more * frames(sample)));
        }
        double loud = volume * faded(clip, moment);
        if (!line.empty()) loud *= along(line, sourceAt(*sequence_, clip, moment));
        if (soft.start) loud *= softly(samples.start + n - starts);
        if (soft.end) loud *= softly(ends - 1 - samples.start - n);
        if (clip.levels.under) {
            const double share = low_[static_cast<std::size_t>(samples.start + n - lowFirst_)];
            if (share > 0) loud *= std::pow(10, -static_cast<double>(clip.levels.under) * share / 20);
        }
        if (layer.partner) {
            const double turn = layer.entered(moment + static_cast<double>(clip.frames.start)) * std::numbers::pi / 2;
            loud *= layer.leaving ? std::cos(turn) : std::sin(turn);
        }
        const double leftGain = loud * toLeft, rightGain = loud * toRight;
        if (shift == 0 && cutoff == 1) {
            output[0] += static_cast<float>(leftGain * static_cast<double>(input[(at - low) * 2]));
            output[1] += static_cast<float>(rightGain * static_cast<double>(input[(at - low) * 2 + 1]));
        } else {
            double left = 0, right = 0;
            for (std::int64_t k = 1 - reach; k <= reach; ++k) {
                const double x = std::abs(static_cast<double>(k) - shift) * cutoff * steps;
                if (x >= lobes * steps) continue;
                const auto i = static_cast<std::size_t>(x);
                const double weight = table[i] + (table[i + 1] - table[i]) * (x - static_cast<double>(i));
                left += weight * static_cast<double>(input[(at - low + k) * 2]);
                right += weight * static_cast<double>(input[(at - low + k) * 2 + 1]);
            }
            output[0] += static_cast<float>(left * cutoff * leftGain);
            output[1] += static_cast<float>(right * cutoff * rightGain);
        }
        if (bent) continue;
        if (clip.reversed) {
            at -= whole;
            fraction -= advance;
            if (fraction < 0) {
                fraction += denominator;
                --at;
            }
        } else {
            at += whole;
            fraction += advance;
            if (fraction >= denominator) {
                fraction -= denominator;
                ++at;
            }
        }
    }
}

// Fills a bus for a range that may begin before the sequence. Requests overlap by the
// reach of the limiter, and the overlap is not mixed again. The others are all clips but
// those that go lower under them.
std::optional<Error> Mixer::fill(Bus& bus, Range range, Part part, Space space, std::stop_token stop) {
    std::vector<float> out(static_cast<std::size_t>(range.end - range.start) * 2);
    std::int64_t first = range.start;
    const std::int64_t known = bus.first + static_cast<std::int64_t>(bus.samples.size() / 2);
    if (first >= bus.first && first < known) {
        const std::int64_t end = std::min(known, range.end);
        std::copy(bus.samples.begin() + (first - bus.first) * 2, bus.samples.begin() + (end - bus.first) * 2, out.begin());
        first = end;
    }
    const auto fresh = (first - range.start) * 2;
    first = std::max<std::int64_t>(0, first);
    const std::int64_t last = range.end;
    if (first < last) {
        if (ducks_ && part != Part::Others) {
            const Ducker ducker(sequence_->sampleRate);
            // From the same place for every bus, so that nothing is mixed again.
            const std::int64_t from = part == Part::Inside ? range.start : first - far_;
            const Range wider{from - ducker.before(), checkedAdd(last, ducker.after())};
            if (const auto error = fill(others_, wider, Part::Others, {}, stop)) return error;
            const auto beginning = others_.samples.begin() + (first - from) * 2;
            low_ = ducker.shares(first, last - first, {beginning, others_.samples.end()});
            lowFirst_ = first;
            if (part == Part::All) std::copy_n(beginning + ducker.before() * 2, (last - first) * 2, out.begin() + (first - range.start) * 2);
        }
        // One frame more on each side covers the rounding of the boundaries.
        const Rational perSample = sequence_->rate / Rational{sequence_->sampleRate};
        const Range frames{std::max<std::int64_t>(0, floor(Rational{first} * perSample) - 1),
                           floor(Rational{last} * perSample) + 2};
        const auto plan = Plan::compile(*sequence_, frames);
        if (!plan) return plan.error();
        for (const Span& span : (*plan)->spans()) {
            const Range samples{std::max(first, boundary(span.frames.start, *sequence_)),
                                std::min(last, boundary(span.frames.end, *sequence_))};
            if (samples.empty()) continue;
            for (const Layer& layer : span.audio)
                if (part == Part::Inside ? layer.clip.levels.space == space : !ducks_ || (layer.clip.levels.under == 0) == (part == Part::Others))
                    mix(layer, samples, range.start, out, stop);
        }
        if (part == Part::All)
            for (auto& [where, heard] : inside_) {
                if (const auto error = fill(heard, {first - far_, last}, Part::Inside, where, stop)) return error;
                const auto back = reverbs_.at(where.room).apply(heard.samples.data(), last - first);
                const float share = static_cast<float>(where.amount) / 100;
                float* to = out.data() + (first - range.start) * 2;
                for (const float value : back) *to++ += share * value;
            }
    }
    if (stop.stop_requested()) return Error::Cancelled;
    // A damaged file can contain values that are not numbers.
    for (auto value = out.begin() + fresh; value != out.end(); ++value)
        if (!std::isfinite(*value)) *value = 0;
    bus = {range.start, std::move(out)};
    return std::nullopt;
}

Result<std::vector<float>> Mixer::read(std::int64_t first, int count, std::stop_token stop) {
    if (!sequence_ || first < 0 || count <= 0 || count > sequence_->sampleRate * 10) return Error::InvalidArgument;
    try {
        const std::int64_t reach = std::max(1, sequence_->sampleRate / 100), last = checkedAdd(first, count);
        if (const auto error = fill(sum_, {first - 2 * reach, checkedAdd(last, 2 * reach)}, Part::All, {}, stop)) return *error;
        const std::vector<float>& sum = sum_.samples;
        std::vector<float> out(sum.begin() + 4 * reach, sum.end() - 4 * reach);
        if (gain_ != 1)
            for (float& value : out) value = static_cast<float>(static_cast<double>(value) * gain_);
        reduction_ = 1;

        // How much each sample is too loud, as a share to take away.
        const std::size_t size = sum.size() / 2;
        std::vector<double> excess(size);
        bool loud = false;
        for (std::size_t i = 0; i < size; ++i) {
            const double peak = gain_ * static_cast<double>(std::max(std::abs(sum[i * 2]), std::abs(sum[i * 2 + 1])));
            if (peak > 1) {
                excess[i] = 1 - 1 / peak;
                loud = true;
            }
        }
        if (!loud) return out;

        // The largest excess within the reach, then a weighted average over the same
        // reach. Every value in that average covers the sample in its middle, so the
        // result is always enough. It depends on the position alone.
        const auto width = static_cast<std::size_t>(2 * reach + 1);
        std::vector<double> held(size - width + 1);
        std::deque<std::size_t> largest;
        for (std::size_t i = 0; i < size; ++i) {
            while (!largest.empty() && excess[largest.back()] <= excess[i]) largest.pop_back();
            largest.push_back(i);
            if (largest.front() + width <= i) largest.pop_front();
            if (i + 1 >= width) held[i + 1 - width] = excess[largest.front()];
        }
        std::vector<double> weights(width);
        for (std::size_t i = 0; i < width; ++i)
            weights[i] = (1 - std::cos(2 * std::numbers::pi * static_cast<double>(i + 1) / static_cast<double>(width + 1))) / static_cast<double>(width + 1);
        for (std::size_t n = 0; n < static_cast<std::size_t>(count); ++n) {
            double less = 0;
            for (std::size_t i = 0; i < width; ++i) less += weights[i] * held[n + i];
            if (less == 0) continue;
            reduction_ = std::min(reduction_, 1 - less);
            for (float* value : {&out[n * 2], &out[n * 2 + 1]})
                *value = std::clamp(static_cast<float>(static_cast<double>(*value) * (1 - less)), -1.f, 1.f); // rounding only
        }
        return out;
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
}

} // namespace librestory
