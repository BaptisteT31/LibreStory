// SPDX-License-Identifier: GPL-3.0-only
#include "core/plan/plan.hpp"

#include <limits>

#include "core/edit/session.hpp"
#include "tests/check.hpp"

using namespace librestory;

int main() {
    Session session = *Session::create({30000, 1001}, 48000);
    const AssetId asset = *session.addAsset({Rational{0}, Rational{100}});
    const TrackId low = session.addTrack(TrackKind::Video);
    const TrackId top = session.addTrack(TrackKind::Video);
    const TrackId audio = session.addTrack(TrackKind::Audio);
    const Clip base{{}, {}, asset, {0, 60}, Rational{0}, Rational{1}, false};
    Clip overlay = base;
    overlay.frames = {20, 30};
    overlay.sourceIn = Rational{5};
    overlay.speed = Rational{2};
    overlay.reversed = true;
    Clip later = base;
    later.frames = {80, 100};
    CHECK(session.apply(session.revision(),
                        std::vector<InsertClip>{{low, base}, {top, overlay}, {audio, base}, {low, later}}));

    const auto snapshot = session.snapshot();
    const auto full = *Plan::compile(*snapshot, {0, 120});
    CHECK(full->spans().size() == 6);
    CHECK(full->at(19)->video.size() == 1 && full->at(20)->video.size() == 2 && full->at(30)->video.size() == 1);
    CHECK(full->at(20)->video[0].track == low && full->at(20)->video[1].track == top);
    // A gap is black and silent. It never repeats an earlier picture.
    CHECK(full->at(60)->video.empty() && full->at(60)->audio.empty() && full->at(79)->video.empty());
    CHECK(full->at(100)->video.empty() && !full->at(120) && !full->at(-1));

    // Reverse uses the same source intervals as forward, in the opposite order.
    const Clip& reversed = full->at(20)->video[1].clip;
    Clip forward = reversed;
    forward.reversed = false;
    for (std::int64_t i = 0; i < 10; ++i)
        CHECK(full->source(reversed, 20 + i) == full->source(forward, 29 - i));
    CHECK(full->source(reversed, 29).start == Rational{5});
    CHECK(full->source(reversed, 20).end == Rational{5} + Rational(20 * 1001, 30000));

    // Any range export sees exactly what the full plan shows.
    for (std::int64_t start = 0; start < 120; start += 7) {
        const auto part = *Plan::compile(*snapshot, {start, 120});
        for (std::int64_t frame = start; frame < 120; ++frame) {
            const Span& a = *full->at(frame);
            const Span& b = *part->at(frame);
            CHECK(a.video.size() == b.video.size() && a.audio.size() == b.audio.size());
            for (std::size_t i = 0; i < a.video.size(); ++i) CHECK(a.video[i].clip == b.video[i].clip);
            CHECK(*full->samples(frame) == *part->samples(frame));
        }
    }
    CHECK(full->samples(0)->start == 0 && full->samples(4)->end == full->samples(5)->start);

    { // Muted tracks, and tracks beside one with solo, leave no trace. Pictures and sounds are apart.
        Session some = *Session::restore(*snapshot, 9, session.nextId());
        const auto before = digest(*some.snapshot());
        const auto at25 = [&] {
            const auto plan = *Plan::compile(*some.snapshot(), {0, 120});
            std::vector<TrackId> tracks;
            for (const auto* layers : {&plan->at(25)->video, &plan->at(25)->audio})
                for (const auto& layer : *layers) tracks.push_back(layer.track);
            return std::pair{tracks, plan->spans().size()};
        };
        using Tracks = std::vector<TrackId>;
        const auto set = [&](TrackId id, TrackState state) {
            const auto revision = some.revision();
            CHECK(*some.setState(id, state) == revision + 1 && digest(*some.snapshot()) != before);
        };
        set(low, {.muted = true});
        CHECK(at25() == std::pair(Tracks{top, audio}, std::size_t{4})); // cut at 20, 30 and 60 only
        set(low, {.solo = true});
        CHECK(at25() == std::pair(Tracks{low, audio}, std::size_t{4}));
        set(top, {.solo = true});
        CHECK(at25().first == (Tracks{low, top, audio}));
        set(low, {.muted = true, .solo = true});
        CHECK(at25().first == (Tracks{top, audio}));
        set(audio, {.muted = true});
        CHECK(at25().first == Tracks{top});
        for (const TrackId id : {low, top, audio}) CHECK(some.setState(id, {}));
        CHECK(digest(*some.snapshot()) == before && !some.canUndo());
        CHECK(some.setState({999}, {}).error() == Error::UnknownTrack);
    }

    // A plan stays valid while editing continues.
    const Clip first = full->at(0)->video[0].clip;
    CHECK(session.apply(session.revision(), RemoveClip{first.id}));
    CHECK(full->at(0)->video[0].clip == first);
    CHECK((*Plan::compile(*session.snapshot(), {0, 120}))->at(0)->video.empty());

    { // A crossfade: the first clip goes on under the second one.
        for (const bool backward : {false, true}) {
            Session cut = *Session::create({25}, 48000);
            const AssetId film = *cut.addAsset({Rational{0}, Rational{10}});
            const TrackId line = cut.addTrack(TrackKind::Video);
            CHECK(cut.apply(cut.revision(), std::vector<InsertClip>{{line, {{}, {}, film, {0, 20}, Rational{2}, Rational{2}, backward}},
                                                                    {line, {{}, {}, film, {20, 50}, Rational{6}, Rational{1}, false, {}, {Rational{1}, 0, 0, 10}}}}));
            const auto sequence = cut.snapshot();
            const Clip leaves = sequence->tracks[0]->clips[0], enters = sequence->tracks[0]->clips[1];
            const auto plan = *Plan::compile(*sequence, {0, 60});
            CHECK(plan->spans().size() == 4 && plan->spans()[1].frames == (Range{20, 30}) && plan->spans()[2].frames == (Range{30, 50}));
            CHECK(plan->at(19)->video.size() == 1 && plan->at(30)->video.size() == 1 && !plan->at(30)->video[0].partner);
            const auto& both = plan->at(25)->video;
            CHECK(both.size() == 2 && both[0].leaving && !both[1].leaving && both[0].partner == enters.id && both[1].partner == leaves.id);
            CHECK(both[1].clip == enters && both[0].entered(20) == 0 && both[0].entered(25) == .5 && both[1].entered(31) == 1);
            for (std::int64_t frame = 0; frame < 30; ++frame) { // two source frames each, without a jump at the cut
                const Rational start = backward ? Rational{2} + Rational(2 * (19 - frame), 25) : Rational{2} + Rational(2 * frame, 25);
                CHECK(plan->source(plan->at(frame)->video[0].clip, frame) == (SourceInterval{start, start + Rational(2, 25)}));
            }
            // Each clip keeps its side, also when the plan starts later.
            CHECK(!plan->at(0)->video[0].side && !both[0].side && both[1].side && plan->at(40)->video[0].side);
            CHECK((*Plan::compile(*sequence, {40, 41}))->at(40)->video[0].side);
            const auto late = *Plan::compile(*sequence, {27, 28}); // from the middle
            CHECK(late->spans().size() == 1 && late->at(27)->video.size() == 2 && late->at(27)->video[0].clip == both[0].clip && late->at(27)->video[1].side);
        }
    }
    // It goes on getting slower there, frame after frame.
    for (const bool backward : {false, true}) {
        Session cut = *Session::create({25}, 48000);
        const AssetId film = *cut.addAsset({Rational{0}, Rational{10}});
        const TrackId line = cut.addTrack(TrackKind::Video);
        Clip slower{{}, {}, film, {0, 20}, Rational{5}, Rational{2}, backward};
        slower.ramp = Rational(-1, 20);
        CHECK(cut.apply(cut.revision(), std::vector<InsertClip>{{line, slower}, {line, {{}, {}, film, {20, 50}, Rational{6}, Rational{1}, false, {}, {Rational{1}, 0, 0, 10}}}}));
        const auto plan = *Plan::compile(*cut.snapshot(), {0, 50});
        CHECK(plan->at(29)->video.size() == 2 && plan->at(30)->video.size() == 1);
        for (std::int64_t frame = 0; frame < 30; ++frame) {
            const auto shown = plan->source(plan->at(frame)->video[0].clip, frame);
            CHECK(shown.end - shown.start == (Rational{2} - Rational(2 * frame + 1, 40)) / Rational{25});
            if (frame == 0) continue;
            const auto before = plan->source(plan->at(frame - 1)->video[0].clip, frame - 1);
            CHECK(backward ? shown.end == before.start : shown.start == before.end);
        }
    }
    // Only as long as its file goes on, which is longer the slower it gets.
    for (const bool backward : {false, true}) {
        Sequence little;
        little.rate = Rational{25};
        Clip slower{{1}, {}, {1}, {0, 20}, Rational{1}, Rational{2}, backward};
        slower.ramp = Rational(-1, 20);
        const Clip next{{2}, {}, {1}, {20, 50}, Rational{0}, Rational{1}, false, {}, {Rational{1}, 0, 0, 10}};
        const Rational used = sourceSpan(little, slower, 20), more = (Rational{1} - Rational(3, 40)) * Rational{3} / Rational{25}; // three frames
        for (const auto& [rest, frames] : {std::pair{more, 3}, {more - Rational(1, 1000), 2}, {Rational{0}, 0}, {Rational{1}, 10}}) {
            little.assets[{1}] = backward ? Asset{Rational{1} - rest, Rational{9}} : Asset{Rational{0}, Rational{1} + used + rest};
            CHECK(crossfade(little, &slower, next) == frames);
        }
    }
    CHECK(Plan::compile(*snapshot, {5, 5}).error() == Error::InvalidArgument);
    CHECK(Plan::compile(*snapshot, {-1, 5}).error() == Error::InvalidArgument);
    CHECK(Plan::compile(*snapshot, {0, std::numeric_limits<std::int64_t>::max()}).error() == Error::Overflow);
}
