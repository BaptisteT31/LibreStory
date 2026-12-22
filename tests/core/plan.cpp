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

    // A plan stays valid while editing continues.
    const Clip first = full->at(0)->video[0].clip;
    CHECK(session.apply(session.revision(), RemoveClip{first.id}));
    CHECK(full->at(0)->video[0].clip == first);
    CHECK((*Plan::compile(*session.snapshot(), {0, 120}))->at(0)->video.empty());

    CHECK(Plan::compile(*snapshot, {5, 5}).error() == Error::InvalidArgument);
    CHECK(Plan::compile(*snapshot, {-1, 5}).error() == Error::InvalidArgument);
    CHECK(Plan::compile(*snapshot, {0, std::numeric_limits<std::int64_t>::max()}).error() == Error::Overflow);
}
