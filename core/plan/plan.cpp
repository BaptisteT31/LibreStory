// SPDX-License-Identifier: GPL-3.0-only
#include "core/plan/plan.hpp"

#include <algorithm>

namespace librestory {

Result<std::shared_ptr<const Plan>> Plan::compile(const Sequence& sequence, Range frames) {
    if (frames.start < 0 || frames.empty()) return Error::InvalidArgument;
    if (const auto last = sampleBoundary(frames.end, sequence.rate, sequence.sampleRate); !last)
        return last.error();

    std::vector<std::int64_t> cuts{frames.start, frames.end};
    for (const auto& track : sequence.tracks)
        for (const auto& clip : track->clips)
            for (const std::int64_t edge : {clip.frames.start, clip.frames.end})
                if (edge > frames.start && edge < frames.end) cuts.push_back(edge);
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

    auto plan = std::make_shared<Plan>();
    plan->frames_ = frames;
    plan->rate_ = sequence.rate;
    plan->sampleRate_ = sequence.sampleRate;
    plan->spans_.reserve(cuts.size() - 1);
    std::vector<std::size_t> cursor(sequence.tracks.size());
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        Span span{{cuts[i - 1], cuts[i]}, {}, {}};
        for (std::size_t t = 0; t < sequence.tracks.size(); ++t) {
            const Track& track = *sequence.tracks[t];
            auto& next = cursor[t];
            while (next < track.clips.size() && track.clips[next].frames.end <= span.frames.start) ++next;
            if (next == track.clips.size() || !track.clips[next].frames.contains(span.frames.start)) continue;
            auto& layers = track.kind == TrackKind::Video ? span.video : span.audio;
            layers.push_back({track.id, track.clips[next]});
        }
        plan->spans_.push_back(std::move(span));
    }
    return std::shared_ptr<const Plan>(std::move(plan));
}

const Span* Plan::at(std::int64_t frame) const {
    if (!frames_.contains(frame)) return nullptr;
    const auto next = std::upper_bound(spans_.begin(), spans_.end(), frame,
                                       [](std::int64_t f, const Span& span) { return f < span.frames.start; });
    return &*std::prev(next);
}

SourceInterval Plan::source(const Clip& clip, std::int64_t frame) const {
    const std::int64_t offset = clip.reversed ? clip.frames.end - 1 - frame : frame - clip.frames.start;
    const Rational step = clip.speed / rate_;
    const Rational start = clip.sourceIn + Rational{offset} * step;
    return {start, start + step};
}

Result<Range> Plan::samples(std::int64_t frame) const {
    if (!frames_.contains(frame)) return Error::InvalidArgument;
    const auto start = sampleBoundary(frame, rate_, sampleRate_);
    const auto end = sampleBoundary(frame + 1, rate_, sampleRate_);
    if (!start) return start.error();
    if (!end) return end.error();
    return Range{*start, *end};
}

} // namespace librestory
