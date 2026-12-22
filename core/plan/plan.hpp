// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/edit/model.hpp"

namespace librestory {

struct Layer {
    TrackId track;
    Clip clip;
    // Both clips of a crossfade name each other and its frames. The one that leaves
    // comes first, directly before the other, and is extended to the last of them.
    ClipId partner = {};
    Range cross = {};
    bool leaving = false;
    // Changes with each crossfade of a track. Clips that overlap differ, so that a
    // reader for each side never has to serve two places at once.
    bool side = false;

    // Share of the clip that enters, from 0 to 1, at a moment in frames of the sequence.
    double entered(double moment) const {
        const double share = (moment - static_cast<double>(cross.start)) / static_cast<double>(cross.end - cross.start);
        return share < 0 ? 0 : share > 1 ? 1 : share;
    }
};

// Constant set of layers over a frame range. No layers means black and silence.
struct Span {
    Range frames;
    std::vector<Layer> video; // bottom to top
    std::vector<Layer> audio;
};

struct SourceInterval {
    Rational start;
    Rational end;
    friend bool operator==(const SourceInterval&, const SourceInterval&) = default;
};

// Immutable result of compiling one revision. The monitor and the export read
// the same plan, and it stays valid while the edit session moves on.
class Plan {
public:
    static Result<std::shared_ptr<const Plan>> compile(const Sequence&, Range frames);

    Range frames() const { return frames_; }
    const std::vector<Span>& spans() const { return spans_; }
    // Nothing outside the compiled range.
    const Span* at(std::int64_t frame) const;
    // Source time shown during one frame. A reversed clip maps the interval first.
    SourceInterval source(const Clip&, std::int64_t frame) const;
    // Half-open range of output samples that belong to one frame.
    Result<Range> samples(std::int64_t frame) const;

private:
    Range frames_;
    Rational rate_;
    std::int32_t sampleRate_ = 0;
    std::vector<Span> spans_; // contiguous over frames_
};

} // namespace librestory
