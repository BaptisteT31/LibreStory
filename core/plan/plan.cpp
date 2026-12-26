// SPDX-License-Identifier: GPL-3.0-only
#include "core/plan/plan.hpp"

#include <algorithm>
#include <stdexcept>

namespace librestory {

Result<std::shared_ptr<const Plan>> Plan::compile(const Sequence& sequence, Range frames) {
    if (frames.start < 0 || frames.empty()) return Error::InvalidArgument;
    if (const auto last = sampleBoundary(frames.end, sequence.rate, sequence.sampleRate); !last)
        return last.error();

    try {
        std::vector<std::int64_t> cuts{frames.start, frames.end};
        std::vector<char> shown; // for each track
        for (const auto& track : sequence.tracks) {
            shown.push_back(active(sequence, *track));
            if (!shown.back()) continue;
            const Clip* before = nullptr;
            for (const auto& clip : track->clips) {
                const std::int64_t entered = clip.frames.start + (clip.levels.crossfade ? crossfade(sequence, before, clip) : 0);
                for (const std::int64_t edge : {clip.frames.start, entered, clip.frames.end})
                    if (edge > frames.start && edge < frames.end) cuts.push_back(edge);
                before = &clip;
            }
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

        auto plan = std::make_shared<Plan>();
        plan->frames_ = frames;
        plan->rate_ = sequence.rate;
        plan->sampleRate_ = sequence.sampleRate;
        plan->spans_.reserve(cuts.size() - 1);
        struct Cursor {
            std::size_t next = 0;
            bool side = false;
        };
        std::vector<Cursor> cursors(sequence.tracks.size());
        for (std::size_t i = 1; i < cuts.size(); ++i) {
            Span span{{cuts[i - 1], cuts[i]}, {}, {}};
            for (std::size_t t = 0; t < sequence.tracks.size(); ++t) {
                if (!shown[t]) continue;
                const Track& track = *sequence.tracks[t];
                auto& [next, side] = cursors[t];
                while (next < track.clips.size() && track.clips[next].frames.end <= span.frames.start) {
                    ++next;
                    if (next < track.clips.size() && track.clips[next].levels.crossfade &&
                        crossfade(sequence, &track.clips[next - 1], track.clips[next])) side = !side;
                }
                if (next == track.clips.size() || !track.clips[next].frames.contains(span.frames.start)) continue;
                auto& layers = track.kind == TrackKind::Video ? span.video : span.audio;
                const Clip& clip = track.clips[next];
                const Clip* before = next ? &track.clips[next - 1] : nullptr;
                const Range cross{clip.frames.start, clip.frames.start + (clip.levels.crossfade ? crossfade(sequence, before, clip) : 0)};
                if (cross.contains(span.frames.start)) {
                    Clip leaving = *before;
                    if (leaving.reversed) leaving.sourceIn = leaving.sourceIn + sourceSpan(sequence, leaving, cross.start - cross.end);
                    leaving.frames.end = cross.end;
                    layers.push_back({track.id, leaving, clip.id, cross, true, !side});
                    layers.push_back({track.id, clip, before->id, cross, false, side});
                } else {
                    layers.push_back({track.id, clip, {}, {}, false, side});
                }
            }
            plan->spans_.push_back(std::move(span));
        }
        return std::shared_ptr<const Plan>(std::move(plan));
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
}

const Span* Plan::at(std::int64_t frame) const {
    if (!frames_.contains(frame)) return nullptr;
    const auto next = std::upper_bound(spans_.begin(), spans_.end(), frame,
                                       [](std::int64_t f, const Span& span) { return f < span.frames.start; });
    return &*std::prev(next);
}

SourceInterval Plan::source(const Clip& clip, std::int64_t frame) const {
    const std::int64_t offset = clip.reversed ? clip.frames.end - 1 - frame : frame - clip.frames.start;
    Sequence timing;
    timing.rate = rate_;
    return {clip.sourceIn + sourceSpan(timing, clip, offset), clip.sourceIn + sourceSpan(timing, clip, offset + 1)};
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
