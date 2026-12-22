// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/edit/model.hpp"

namespace librestory {

struct Layer {
    TrackId track;
    Clip clip;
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
