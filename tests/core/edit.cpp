// SPDX-License-Identifier: GPL-3.0-only
#include "core/edit/session.hpp"

#include <set>
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

#include "tests/check.hpp"

using namespace librestory;

namespace {

struct Fixture {
    Session session = *Session::create({30000, 1001}, 48000);
    AssetId asset = *session.addAsset({Rational{-1}, Rational{100}});
    TrackId video = session.addTrack(TrackKind::Video);
    TrackId audio = session.addTrack(TrackKind::Audio);

    Result<ChangeSet> apply(const Command& command) { return session.apply(session.revision(), command); }

    // A linked picture and sound pair. Returns the picture.
    ClipId pair(Range frames, Rational in, bool reversed = false) {
        const LinkId link = session.newLink();
        const Clip clip{{}, link, asset, frames, in, Rational{1}, reversed};
        const auto result = apply(std::vector<InsertClip>{{video, clip}, {audio, clip}});
        CHECK(result);
        return result->clips[0].after->id;
    }
    std::vector<Clip> clips(std::size_t track) const { return session.snapshot()->tracks[track]->clips; }
};

template <class C>
void rejected(Fixture& f, const C& command, Error error) {
    const auto before = f.session.snapshot();
    const auto revision = f.session.revision();
    const auto result = f.apply(command);
    CHECK(!result && result.error() == error);
    CHECK(f.session.snapshot() == before && f.session.revision() == revision);
}

void splitMakesIndependentHalves(bool reversed) {
    Fixture f;
    const ClipId id = f.pair({10, 110}, Rational{2}, reversed);
    const auto original = f.session.snapshot();
    CHECK(f.apply(SplitClip{id, 40}));
    const auto halves = f.clips(0);
    CHECK(halves.size() == 2 && f.clips(1).size() == 2);
    CHECK((halves[0].frames == Range{10, 40}) && (halves[1].frames == Range{40, 110}));
    CHECK(halves[0].link != halves[1].link && halves[1].link == f.clips(1)[1].link);
    // The halves cover the original source without a gap or an overlap.
    const auto& low = reversed ? halves[1] : halves[0];
    const auto& high = reversed ? halves[0] : halves[1];
    CHECK(low.sourceIn == Rational{2});
    CHECK(low.sourceIn + sourceSpan(*original, low, low.frames.end - low.frames.start) == high.sourceIn);
    // Deleting one half leaves the other pair in place.
    CHECK(f.apply(RemoveClip{halves[1].id}));
    CHECK(f.clips(0).size() == 1 && f.clips(1).size() == 1 && f.clips(1)[0].frames.end == 40);
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()));
    CHECK(equal(*f.session.snapshot(), *original) && digest(*f.session.snapshot()) == digest(*original));
    // Trimming the tail back over the split gives the original clip.
    CHECK(f.session.redo(f.session.revision()) && f.session.redo(f.session.revision()));
    CHECK(f.apply(TrimTail{id, 70}));
    CHECK(f.clips(0)[0] == original->tracks[0]->clips[0]);
}

void closesGaps() {
    Fixture f;
    const TrackId music = f.session.addTrack(TrackKind::Audio);
    f.pair({0, 50}, Rational{0});
    const ClipId b = f.pair({60, 100}, Rational{0});
    f.pair({110, 150}, Rational{0});
    f.pair({150, 160}, Rational{0});
    CHECK(f.apply(std::vector<InsertClip>{{music, {{}, {}, f.asset, {0, 160}, Rational{0}, Rational{1}, false}}}));
    const auto start = f.session.snapshot();
    CHECK(f.apply(RemoveClip{b, true}));
    // Moved back by the length of the clip. The gaps around it and the music stay.
    for (const std::size_t track : {0u, 1u}) {
        const auto clips = f.clips(track);
        CHECK(clips.size() == 3 && clips[1].frames == (Range{70, 110}) && clips[2].frames == (Range{110, 120}));
    }
    CHECK(f.clips(2)[0].frames == (Range{0, 160}));
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *start));
    // A linked clip on another track that has no room there limits all of them.
    const LinkId link = f.session.newLink();
    const Clip late{{}, link, f.asset, {170, 180}, Rational{0}, Rational{1}, false};
    CHECK(f.apply(std::vector<InsertClip>{{f.video, late}, {music, late}}));
    CHECK(f.apply(RemoveClip{b, true}));
    CHECK(f.clips(0)[3].frames == (Range{160, 170}) && f.clips(2)[1].frames == (Range{160, 170}) && f.clips(1)[1].frames == (Range{100, 140}));
    CHECK(f.session.undo(f.session.revision()));
    // Two empty parts, at the start of the audio and in the middle of the video.
    CHECK(gapAt(*f.session.snapshot()->tracks[0], 55) == (Range{50, 60}) && !gapAt(*f.session.snapshot()->tracks[0], 60));
    CHECK(!gapAt(*f.session.snapshot()->tracks[0], 180) && gapAt(*f.session.snapshot()->tracks[2], 160) == (Range{160, 170}));
    CHECK(f.apply(CloseGap{f.video, 59}));
    CHECK(f.clips(0)[1].frames == (Range{50, 90}) && f.clips(1)[1].frames == (Range{50, 90}) && f.clips(0)[4].frames == (Range{160, 170}));
    rejected(f, CloseGap{f.video, 10}, Error::NoEditPoint);
    rejected(f, CloseGap{f.video, 500}, Error::NoEditPoint);
    rejected(f, CloseGap{{999}, 5}, Error::UnknownTrack);
    rejected(f, CloseGap{f.video, 95}, Error::Overlap); // the music stops the last clip
    CHECK(f.apply(RemoveClip{f.clips(0)[0].id}) && f.apply(MoveClip{f.clips(0)[3].id, 5}));
    CHECK(f.apply(CloseGap{f.audio, 0})); // up to the start. The last clip is not on this track, so it stays.
    CHECK(f.clips(0)[0].frames == (Range{0, 40}) && f.clips(1)[0].frames == (Range{0, 40}) && f.clips(2)[1].frames == (Range{165, 175}));
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()));
    // Nothing moves on a locked track, so nothing moves at all.
    CHECK(f.session.undo(f.session.revision()) && f.session.setState(music, {.locked = true}));
    rejected(f, CloseGap{f.video, 55}, Error::LockedTrack);
    rejected(f, RemoveClip{b, true}, Error::LockedTrack);
}

void textBelongsToOneClip() {
    Fixture f;
    const auto insert = [&](TrackId track, Text text) {
        Clip clip{{}, {}, f.asset, {0, 20}, Rational{0}, Rational{1}, false};
        clip.text = std::move(text);
        return f.apply(std::vector<InsertClip>{{track, clip}});
    };
    CHECK(!insert(f.audio, {"words"}));
    CHECK(!insert(f.video, {"", Rational(1, 2)})); // a size without words
    CHECK(!insert(f.video, {"words", Rational{0}}) && !insert(f.video, {"words", Rational(11, 10)}));
    CHECK(!insert(f.video, {"words", Rational{1}, 0x1000000}) && !insert(f.video, {std::string(10'001, 'a')}));
    const auto drawn = [](std::string font, Rational outline, std::uint32_t color) { return Text{"words", Rational(1, 5), 0, false, std::move(font), false, outline, color}; };
    CHECK(!insert(f.video, drawn(std::string(201, 'a'), {}, 0)) && !insert(f.video, drawn("", Rational(-1, 100), 0)));
    CHECK(!insert(f.video, drawn("", Rational(51, 100), 0)) && !insert(f.video, drawn("", {}, 0x1000000)));
    const auto added = insert(f.video, {"words"});
    CHECK(added);
    const ClipId id = added->clips[0].after->id;
    const auto before = f.session.snapshot();
    const Text other{"more\nwords", Rational(1, 5), 0xff8000, true};
    CHECK(f.apply(WriteText{id, other}) && f.clips(0)[0].text == other && digest(*f.session.snapshot()) != digest(*before));
    for (const Text& look : {Text{other.content, other.size, other.color, true, "Arial"}, Text{other.content, other.size, other.color, true, "", true},
                             Text{other.content, other.size, other.color, true, "", false, Rational(1, 10)}, Text{other.content, other.size, other.color, true, "", false, {}, 5}}) {
        const auto plain = digest(*f.session.snapshot());
        CHECK(f.apply(WriteText{id, look}) && digest(*f.session.snapshot()) != plain && f.session.undo(f.session.revision()));
    }
    CHECK(f.apply(SplitClip{id, 5}) && f.clips(0)[1].text == other);
    CHECK(f.apply(WriteText{id, {"left"}}) && f.clips(0)[1].text == other);
    CHECK(f.apply(WriteText{id, {}}).error() == Error::InvalidArgument);
    for (int i = 0; i < 3; ++i) CHECK(f.session.undo(f.session.revision()));
    CHECK(equal(*f.session.snapshot(), *before));
    const ClipId film = f.pair({30, 40}, Rational{0});
    CHECK(f.apply(WriteText{film, other}).error() == Error::InvalidArgument); // it shows a file
}

void textsShareAStyle() {
    Fixture f;
    const auto insert = [&](std::int64_t start, Text text) {
        Clip clip{{}, {}, f.asset, {start, start + 10}, Rational{0}, Rational{1}, false};
        clip.text = std::move(text);
        clip.levels.fadeIn = start / 10;
        const auto added = f.apply(std::vector<InsertClip>{{f.video, clip}});
        CHECK(added);
        return added->clips[0].after->id;
    };
    const ClipId first = insert(0, {"one"}), second = insert(20, {"two", Rational(1, 5), 0xff8000, true, "Arial", true, Rational(1, 9), 7});
    insert(40, {"three\n3", Rational(1, 10)});
    const ClipId film = f.pair({60, 70}, Rational{0});
    CHECK(f.apply(StyleTexts{film}).error() == Error::InvalidArgument && f.apply(StyleTexts{{999}}).error() == Error::UnknownClip);
    Placement low;
    low.y = Rational(1, 3);
    CHECK(f.apply(PlaceClip{second, low, {}, {{Rational{1}, low}, {Rational{2}, {}}}}) && f.apply(SmoothClip{second}));
    const auto before = f.session.snapshot();
    const auto changed = f.apply(StyleTexts{second});
    CHECK(changed && changed->clips.size() == 2);
    const char* words[] = {"one", "two", "three\n3"};
    for (std::size_t i = 0; i < 3; ++i) {
        Clip expected = before->tracks[0]->clips[i];
        expected.text = {words[i], Rational(1, 5), 0xff8000, true, "Arial", true, Rational(1, 9), 7};
        expected.placement = low;
        expected.path = before->tracks[0]->clips[1].path;
        expected.smooth = true;
        CHECK(f.clips(0)[i] == expected);
    }
    CHECK(f.clips(0)[3] == before->tracks[0]->clips[3]); // the film
    CHECK(f.apply(StyleTexts{first}).error() == Error::InvalidArgument); // nothing left to change
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
}

void coversHide() {
    Fixture f;
    const Cover box{Rational(1, 3), Rational(1, 5), Rational(1, 20)};
    const auto insert = [&](TrackId track, Cover cover, Placement placement = {}, Text text = {}) {
        Clip clip{{}, {}, f.asset, {0, 20}, Rational{0}, Rational{1}, false, placement};
        clip.cover = cover;
        clip.text = std::move(text);
        return f.apply(std::vector<InsertClip>{{track, clip}});
    };
    Placement larger, cropped, moved;
    larger.scale = Rational{2};
    cropped.left = Rational(1, 10);
    moved.x = Rational(1, 4);
    moved.opacity = Rational(1, 2);
    CHECK(!insert(f.audio, box) && !insert(f.video, box, larger) && !insert(f.video, box, cropped) && !insert(f.video, box, {}, {"words"}));
    for (const Cover& bad : {Cover{box.width, Rational{0}, {}}, {Rational{0}, box.height, {}}, {Rational{3}, box.height, {}}, {box.width, Rational{3}, {}},
                             {box.width, box.height, Rational{1}}, {box.width, box.height, Rational{-1}}, {Rational{-1}, box.height, {}}})
        CHECK(!insert(f.video, bad));
    const auto added = insert(f.video, box, moved);
    CHECK(added);
    const ClipId id = added->clips[0].after->id;
    const auto before = f.session.snapshot();
    const Cover solid{Rational{1}, Rational(1, 2), Rational{0}};
    CHECK(f.apply(CoverClip{id, {}, solid}) && f.clips(0)[0].cover == solid && f.clips(0)[0].placement == Placement{} && digest(*f.session.snapshot()) != digest(*before));
    CHECK(f.apply(SplitClip{id, 5}) && f.clips(0)[1].cover == solid);
    CHECK(!f.apply(CoverClip{id, {}, {}}) && !f.apply(PlaceClip{id, larger}) && !f.apply(WriteText{id, {"words"}}));
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
    const ClipId film = f.pair({30, 40}, Rational{0});
    CHECK(!f.apply(CoverClip{film, {}, box})); // it shows a file
}

void mediaCanMove() {
    Fixture f;
    const ClipId id = f.pair({0, 10}, Rational{0});
    CHECK(f.apply(MoveClip{id, 5}));
    const Asset old = f.session.snapshot()->assets.at(f.asset);
    const auto revision = f.session.revision();
    CHECK(f.session.setSource(f.asset, "other.mkv", 3) && f.session.revision() == revision + 1);
    const Asset now = f.session.snapshot()->assets.at(f.asset);
    CHECK(now.file == "other.mkv" && now.stream == 3 && now.start == old.start && now.end == old.end);
    CHECK(f.session.undo(f.session.revision()) && f.clips(0)[0].frames.start == 0 && f.session.snapshot()->assets.at(f.asset) == now);
    CHECK(!f.session.setSource(f.asset, "a", -1) && f.session.setSource(AssetId{999}, "a", 0).error() == Error::UnknownAsset);
}

void markersStay() {
    Fixture f;
    const ClipId id = f.pair({0, 10}, Rational{0});
    CHECK(f.session.setMarker(5, "a") && f.session.setMarker(7, "") && f.session.setMarker(5, "b"));
    CHECK(f.session.snapshot()->markers == (std::map<std::int64_t, std::string>{{5, "b"}, {7, ""}}));
    CHECK(f.apply(MoveClip{id, 5}) && f.session.undo(f.session.revision()) && f.session.snapshot()->markers.size() == 2);
    CHECK(f.session.setMarker(5, std::nullopt) && f.session.setMarker(6, std::nullopt) && f.session.snapshot()->markers.size() == 1);
    CHECK(!f.session.setMarker(-1, "a") && !f.session.setMarker(1, std::string(1001, 'a')));
}

void canvasChanges() {
    Fixture f;
    const ClipId id = f.pair({0, 10}, Rational{0});
    const auto before = digest(*f.session.snapshot());
    CHECK(f.session.setCanvas(1080, 1920) && f.session.snapshot()->width == 1080 && f.session.snapshot()->height == 1920 && digest(*f.session.snapshot()) != before);
    for (const auto& [width, height] : {std::pair{1081, 1920}, {1080, 1921}, {14, 1920}, {1080, 16386}, {0, 0}, {-1080, 1920}}) CHECK(!f.session.setCanvas(width, height));
    // Older edits can still be undone, and the shape stays.
    CHECK(f.apply(MoveClip{id, 5}) && f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()) && f.clips(0).empty());
    CHECK(f.session.snapshot()->width == 1080 && f.session.redo(f.session.revision()));
}

// The parts of one recording go to one place, and nothing else moves.
void partsGoTogether() {
    Fixture f;
    const ClipId first = f.pair({0, 50}, Rational{0});
    CHECK(f.apply(SplitClip{first, 20}) && f.apply(SplitClip{first, 10}) && f.clips(0).size() == 3);
    const AssetId other = *f.session.addAsset({Rational{0}, Rational{10}});
    Clip logo{{}, {}, other, {60, 70}, Rational{0}, Rational{1}, false}, words{{}, {}, f.asset, {70, 80}, Rational{0}, Rational{1}, false};
    words.text.content = "words";
    CHECK(f.apply(std::vector<InsertClip>{{f.video, logo}, {f.video, words}}));
    Placement corner, middle;
    corner.scale = Rational(1, 4);
    corner.x = Rational(3, 8);
    corner.left = Rational(1, 10);
    corner.opacity = Rational(1, 2);
    middle.scale = Rational(1, 4);
    const std::vector<Pose> path{{Rational(1, 5), corner}, {Rational(3, 5), middle}};
    CHECK(f.apply(PlaceClip{first, corner, {}, path}) && f.apply(SmoothClip{first}));
    const auto before = f.session.snapshot();
    CHECK(f.apply(PlaceLike{first}));
    const auto parts = f.clips(0);
    for (std::size_t i = 0; i < 3; ++i) CHECK(parts[i].placement == corner && parts[i].path == path && parts[i].smooth && parts[i].frames == before->tracks[0]->clips[i].frames);
    CHECK(parts[3] == before->tracks[0]->clips[3] && parts[4] == before->tracks[0]->clips[4]);
    CHECK(f.apply(PlaceLike{first}).error() == Error::InvalidArgument); // nothing left to move
    CHECK(f.apply(PlaceLike{parts[4].id}).error() == Error::InvalidArgument && f.apply(PlaceLike{f.clips(1)[0].id}).error() == Error::InvalidArgument && f.apply(PlaceLike{{999}}).error() == Error::UnknownClip);
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
}

void givesSettings() {
    Fixture f;
    const AssetId other = *f.session.addAsset({Rational{0}, Rational{100}});
    const auto clip = [&](AssetId asset, std::int64_t start) { return Clip{{}, {}, asset, {start, start + 10}, Rational{0}, Rational{1}, false}; };
    // On the picture track: the model, a part of the same file, another file, a text and a cover.
    Clip model = clip(f.asset, 0), title = clip(f.asset, 30), hidden = clip(f.asset, 40);
    model.placement.scale = Rational(1, 4);
    model.path = {{Rational{0}, model.placement}, {Rational(1, 5), Placement{}}};
    model.smooth = true;
    model.grade.warmth = Rational(1, 2);
    model.blend = Blend::Screen;
    model.levels.fadeIn = 3;
    title.text = {"Words", Rational(1, 5), 0xff0000, true};
    title.placement.y = Rational(1, 3);
    hidden.cover = {Rational(1, 2), Rational(1, 3), Rational(1, 10)};
    Clip same = clip(f.asset, 10), foreign = clip(other, 20), caption = clip(f.asset, 50), box = clip(f.asset, 60);
    foreign.path = {{Rational{0}, {}}, {Rational(1, 5), model.placement}};
    foreign.levels.fadeOut = 2;
    caption.text.content = "More";
    box.cover = {Rational(1, 9), Rational(1, 9), {}};
    Clip voice = clip(f.asset, 0), later = clip(f.asset, 10), song = clip(other, 20);
    voice.levels = {Rational(1, 2), 1, 2, 0, Rational(-1, 2), 80, Rational(1, 2), Rational{-20}, 12, true, {{Rational{0}, Rational{2}}}, 9, {1, 2, 3}};
    voice.levels.space = {Room::Echo, 40};
    song.levels.fadeIn = 4;
    song.levels.line = {{Rational{1}, Rational{0}}};
    std::vector<InsertClip> inserts;
    for (const Clip& one : {model, same, foreign, title, hidden, caption, box}) inserts.push_back({f.video, one});
    for (const Clip& one : {voice, later, song}) inserts.push_back({f.audio, one});
    CHECK(f.apply(inserts));
    const auto before = f.session.snapshot();
    const auto v = f.clips(0), a = f.clips(1);
    const std::vector<std::pair<TrackKind, Clip>> like{{TrackKind::Video, v[0]}, {TrackKind::Video, v[1]}, {TrackKind::Video, v[3]}, {TrackKind::Video, v[4]}, {TrackKind::Audio, a[0]}};
    CHECK(f.apply(StyleClips{like, {v[1].id, v[2].id, v[5].id, v[6].id, a[1].id, a[2].id}}));
    const auto pictures = f.clips(0), sounds = f.clips(1);
    for (const std::size_t i : {0u, 3u, 4u}) CHECK(pictures[i] == v[i]); // not asked for
    Clip want = v[1];
    want.placement = model.placement;
    want.path = model.path;
    want.smooth = true;
    want.grade = model.grade;
    want.blend = Blend::Screen;
    CHECK(pictures[1] == want);
    want = v[2]; // the movement belongs to the other file
    want.placement = model.placement;
    want.path.clear();
    want.grade = model.grade;
    want.blend = Blend::Screen;
    CHECK(pictures[2] == want);
    want = v[5];
    want.text = title.text;
    want.text.content = "More";
    want.placement = title.placement;
    CHECK(pictures[5] == want);
    want = v[6];
    want.cover = hidden.cover;
    CHECK(pictures[6] == want);
    want = a[1];
    want.levels = voice.levels;
    want.levels.fadeIn = want.levels.fadeOut = 0;
    want.levels.keepPitch = false;
    want.levels.line.clear();
    CHECK(sounds[1] == want);
    want = a[2];
    want.levels.volume = Rational(1, 2);
    want.levels.balance = Rational(-1, 2);
    want.levels.lowCut = 80;
    want.levels.under = 12;
    want.levels.denoise = 9;
    want.levels.tone = {1, 2, 3};
    want.levels.space = {Room::Echo, 40};
    CHECK(sounds[2] == want); // its usual loudness is not that of the voice
    CHECK(f.apply(StyleClips{like, {v[1].id}}).error() == Error::InvalidArgument); // it has them
    CHECK(f.apply(StyleClips{{{TrackKind::Audio, a[0]}}, {v[1].id}}).error() == Error::InvalidArgument); // nothing for a picture
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
}

// Where each frame of a track comes from. Cutting parts must only take frames out.
using Shown = std::vector<std::pair<std::int64_t, Rational>>;
Shown shown(const Sequence& sequence, std::size_t track) {
    Shown result;
    for (const auto& clip : sequence.tracks[track]->clips)
        for (std::int64_t frame = clip.frames.start; frame < clip.frames.end; ++frame)
            result.emplace_back(frame, clip.sourceIn + sourceSpan(sequence, clip, clip.reversed ? clip.frames.end - 1 - frame : frame - clip.frames.start));
    return result;
}

void cutsParts() {
    std::mt19937 random(11);
    const auto pick = [&](int low, int high) { return low + static_cast<std::int64_t>(random() % static_cast<unsigned>(high - low + 1)); };
    for (int round = 0; round < 300; ++round) {
        Fixture f;
        const LinkId link = f.session.newLink();
        const Rational speed = round % 3 ? Rational{1} : Rational(3, 2);
        const std::int64_t early = pick(-9, 9), late = pick(-9, 9);
        // The picture can be longer or shorter than the sound at both ends.
        const Range voice{20, 80}, film{20 - early, 80 + late};
        const auto made = f.apply(std::vector<InsertClip>{{f.audio, {{}, link, f.asset, voice, Rational{10}, speed, round % 2 == 0}},
                                                          {f.video, {{}, link, f.asset, film, Rational{30}, speed, round % 5 == 0}}});
        CHECK(made);
        f.pair({95, 105}, Rational{1});
        const auto before = f.session.snapshot();
        std::vector<Range> parts;
        for (std::int64_t at = round % 4 ? 20 + pick(0, 6) : 20; at < 80; at += pick(1, 20)) {
            const std::int64_t end = std::min<std::int64_t>(80, at + pick(1, 15));
            parts.push_back({at, end});
            at = end;
        }
        std::vector<ClipId> ids;
        CHECK(f.apply(CutParts{made->clips[0].after->id, parts}));
        const auto after = f.session.snapshot();
        for (const std::size_t track : {0u, 1u}) {
            Shown expected;
            for (const auto& [frame, source] : shown(*before, track)) {
                std::int64_t gone = 0;
                bool cut = false;
                for (const Range& part : parts) {
                    cut |= frame >= part.start && frame < part.end;
                    if (part.end <= frame) gone += part.end - part.start;
                }
                if (!cut) expected.emplace_back(frame - gone, source);
            }
            CHECK(shown(*after, track) == expected);
            for (const auto& clip : after->tracks[track]->clips) ids.push_back(clip.id);
        }
        std::ranges::sort(ids);
        CHECK(std::ranges::adjacent_find(ids) == ids.end());
        CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
        CHECK(f.session.redo(f.session.revision()) && equal(*f.session.snapshot(), *after));
    }
    { // What follows comes as near as it can, also behind a shorter linked clip.
        Fixture g;
        const LinkId link = g.session.newLink();
        const auto made = g.apply(std::vector<InsertClip>{{g.audio, {{}, link, g.asset, {0, 100}, Rational{0}, Rational{1}, false, {}, Levels{Rational{1}, 5, 6}}},
                                                          {g.video, {{}, link, g.asset, {10, 60}, Rational{0}, Rational{1}, false}},
                                                          {g.video, {{}, {}, g.asset, {60, 70}, Rational{0}, Rational{1}, false}},
                                                          {g.audio, {{}, {}, g.asset, {100, 110}, Rational{0}, Rational{1}, false}}});
        CHECK(made && g.apply(CutParts{made->clips[0].after->id, {{0, 5}, {20, 30}, {80, 90}}}));
        const auto sound = g.clips(1), film = g.clips(0);
        CHECK(film.size() == 3 && film[0].frames == (Range{5, 15}) && film[1].frames == (Range{15, 45}) && film[2].frames == (Range{45, 55}));
        CHECK(sound.size() == 4 && sound[0].frames == (Range{0, 15}) && sound[1].frames == (Range{15, 65}) && sound[2].frames == (Range{65, 75}) && sound[3].frames == (Range{85, 95}));
        CHECK(sound[0].link == film[0].link && sound[1].link == film[1].link && sound[0].link != sound[1].link && sound[1].link != sound[2].link);
        CHECK(sound[0].levels.fadeIn == 0 && sound[0].levels.fadeOut == 0 && sound[2].levels.fadeOut == 6);
    }
    Fixture f;
    const ClipId id = f.pair({10, 50}, Rational{0});
    for (const auto& parts : std::vector<std::vector<Range>>{{}, {{5, 12}}, {{45, 51}}, {{20, 20}}, {{20, 30}, {29, 35}}, {{30, 35}, {20, 25}}})
        rejected(f, CutParts{id, parts}, Error::InvalidArgument);
    CHECK(f.session.setState(f.video, {.locked = true}));
    rejected(f, CutParts{id, {{20, 30}}}, Error::LockedTrack);
    CHECK(f.session.setState(f.video, {}) && f.apply(CutParts{id, {{10, 50}}}) && f.clips(0).empty() && f.clips(1).empty());
}

void ramps() {
    for (const bool backwards : {false, true})
        for (const auto& [from, to] : {std::pair{Rational{1}, Rational(1, 2)}, {Rational(1, 4), Rational{4}}, {Rational{3}, Rational(1, 10)}, {Rational(999, 1000), Rational{1}}}) {
            Fixture f;
            const ClipId id = f.pair({10, 110}, Rational{2}, backwards);
            const ClipId after = f.pair({115, 125}, Rational{0});
            const auto start = f.session.snapshot();
            const Rational used = Rational{100} / start->rate, end = Rational{2} + used;
            CHECK(f.apply(RampClip{id, from, to, true}));
            const Clip clip = f.clips(0)[0];
            const std::int64_t length = clip.frames.end - clip.frames.start;
            // The same part of the file, but for less than a frame where it ends.
            CHECK(clip.frames.start == 10 && length == floor(Rational{200} / (from + to)) && clip.speed == from && endSpeed(clip) == to);
            const Rational span = sourceSpan(*start, clip, length);
            CHECK(span <= used && used - span < std::max(from, to) / start->rate);
            CHECK(backwards ? clip.sourceIn + span == end : clip.sourceIn == Rational{2});
            CHECK(f.clips(1)[0].frames == clip.frames && f.clips(1)[0].ramp == clip.ramp && f.clips(1)[0].levels.keepPitch && !clip.levels.keepPitch);
            CHECK(f.clips(0)[1].id == after && f.clips(0)[1].frames.start == std::max<std::int64_t>(115, clip.frames.end) && f.clips(1)[1].frames == f.clips(0)[1].frames);
            // Frame by frame, against a plain sum of the speed.
            std::vector<Rational> pictures;
            double sum = 0;
            for (std::int64_t frame = clip.frames.start; frame < clip.frames.end; ++frame) {
                pictures.push_back(pictureTime(*start, clip, frame));
                CHECK(frameOf(*start, clip, pictures.back()) == frame);
                const double low = static_cast<double>(from.num()) / static_cast<double>(from.den()), high = static_cast<double>(to.num()) / static_cast<double>(to.den());
                const double speed = low + (high - low) * (static_cast<double>(frame - clip.frames.start) + .5) / static_cast<double>(length);
                sum += speed * 1001 / 30000;
                const double edge = static_cast<double>(end.num()) / static_cast<double>(end.den()), at = sourceAt(*start, clip, static_cast<double>(frame + 1 - clip.frames.start));
                CHECK(std::abs(at - (backwards ? edge - sum : 2 + sum)) < 1e-9);
                const double shown = static_cast<double>(pictures.back().num()) / static_cast<double>(pictures.back().den()), before = sourceAt(*start, clip, static_cast<double>(frame - clip.frames.start));
                CHECK(shown > std::min(at, before) && shown < std::max(at, before));
            }
            const auto same = [&] {
                std::size_t i = 0;
                for (const Clip& part : f.clips(0)) {
                    if (part.id == after) break;
                    for (std::int64_t frame = part.frames.start; frame < part.frames.end; ++frame, ++i) CHECK(pictureTime(*start, part, frame) == pictures[i]);
                }
                return i == pictures.size();
            };
            // Cuts change nothing, and trimming over one gives the clip back.
            const auto ramped = f.session.snapshot();
            for (const std::int64_t cut : {std::int64_t{11}, 10 + length / 3, clip.frames.end - 1}) {
                CHECK(f.apply(SplitClip{id, cut}) && same() && endSpeed(f.clips(0)[0]) == f.clips(0)[1].speed);
                const ClipId rest = f.clips(0)[1].id;
                CHECK(f.apply(RemoveClip{rest}) && f.apply(TrimTail{id, clip.frames.end - cut}) && f.clips(0)[0] == clip);
                for (int i = 0; i < 3; ++i) CHECK(f.session.undo(f.session.revision()));
                CHECK(f.apply(TrimHead{id, cut - 10}) && f.apply(TrimHead{id, 10 - cut}) && f.clips(0)[0] == clip);
                for (int i = 0; i < 2; ++i) CHECK(f.session.undo(f.session.revision()));
            }
            CHECK(equal(*f.session.snapshot(), *ramped) && digest(*ramped) != digest(*start));
            // The other way around, all pictures come in the opposite order.
            CHECK(f.apply(SpeedClip{id, from, !backwards}));
            const Clip turned = f.clips(0)[0];
            CHECK(turned.frames == clip.frames && turned.speed == to && endSpeed(turned) == from);
            for (std::int64_t i = 0; i < length; ++i) CHECK(frameOf(*start, turned, pictures[static_cast<std::size_t>(i)]) == clip.frames.end - 1 - i);
            CHECK(f.apply(SpeedClip{id, turned.speed, backwards}) && f.clips(0)[0] == clip);
            rejected(f, SpeedClip{id, from * Rational{2}, backwards}, Error::InvalidArgument);
            // As far as the file and the speed allow.
            for (const bool tail : {false, true})
                for (const Rational& seconds : {Rational{0}, Rational(1, 7), Rational{1}}) {
                    const std::int64_t more = longer(*start, clip, tail, seconds);
                    const auto taken = [&](std::int64_t frames) {
                        const double edge = sourceAt(*start, clip, tail ? static_cast<double>(length) : 0), at = sourceAt(*start, clip, static_cast<double>(tail ? length + frames : -frames));
                        return std::abs(at - edge);
                    };
                    const Rational speed = tail ? endSpeed(clip) + clip.ramp * Rational{more + 1} : clip.speed - clip.ramp * Rational{more + 1};
                    const double limit = static_cast<double>(seconds.num()) / static_cast<double>(seconds.den());
                    CHECK(more >= 0 && taken(more) <= limit + 1e-9 && (speed < Rational(1, 10) || speed > Rational{10} || taken(more + 1) > limit - 1e-9));
                }
            // A constant speed is a ramp that does not change.
            CHECK(f.apply(RampClip{id, Rational{1}, Rational{1}}) && f.clips(0)[0].ramp == Rational{0} && f.clips(1)[0].levels.keepPitch);
        }

    // Ramp upon ramp, on parts of parts: the fractions stay short enough.
    Fixture f;
    ClipId id = f.pair({0, 2000}, Rational{0});
    for (int i = 0; i < 12; ++i) {
        CHECK(f.apply(RampClip{id, Rational(1000 + 7 * i, 1000), Rational(1300 - 11 * i, 1000)}));
        const Clip clip = f.clips(0).back();
        CHECK(f.apply(SplitClip{id, clip.frames.start + 37 + i}));
        id = f.clips(0).back().id;
        if (i % 3 == 2) CHECK(f.apply(SpeedClip{id, f.clips(0).back().speed, i % 2 == 0}));
    }

    Fixture g;
    const ClipId a = g.pair({0, 50}, Rational{0});
    rejected(g, RampClip{a, Rational{0}, Rational{1}}, Error::InvalidArgument);
    rejected(g, RampClip{a, Rational{1}, Rational{0}}, Error::InvalidArgument);
    rejected(g, RampClip{a, Rational{100}, Rational{101}}, Error::EmptyClip);
    rejected(g, RampClip{{999}, Rational{1}, Rational{2}}, Error::UnknownClip);
    // The sound of another length would need another part of the ramp.
    const LinkId link = g.session.newLink();
    const auto made = g.apply(std::vector<InsertClip>{{g.video, {{}, link, g.asset, {100, 200}, Rational{0}, Rational{1}, false}}, {g.audio, {{}, link, g.asset, {100, 201}, Rational{0}, Rational{1}, false}}});
    CHECK(made);
    rejected(g, RampClip{made->clips[0].after->id, Rational{1}, Rational{2}}, Error::BrokenLink);
    // A frame that stands still does so without the ramp.
    CHECK(g.apply(RampClip{a, Rational{1}, Rational{2}}) && g.apply(FreezeFrame{a, 10, 5}) && held(g.clips(0)[1]) && g.clips(0)[1].ramp == Rational{0});
    CHECK(g.clips(0)[0].ramp == g.clips(0)[2].ramp && endSpeed(g.clips(0)[0]) == g.clips(0)[2].speed);
    rejected(g, RampClip{g.clips(0)[1].id, Rational{1}, Rational{2}}, Error::InvalidArgument);
}

void changesSpeed() {
    Fixture f;
    const ClipId a = f.pair({10, 110}, Rational{2});
    f.pair({115, 125}, Rational{0});
    f.pair({140, 150}, Rational{0});
    const auto start = f.session.snapshot();
    const auto both = [&](std::size_t i, Range frames) { return f.clips(0)[i].frames == frames && f.clips(1)[i].frames == frames; };
    const auto undone = [&] { return f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *start); };
    // Twice as fast: half as long, the same source, and what follows stays.
    const Rational end = Rational{2} + Rational(100 * 1001, 30000);
    CHECK(f.apply(SpeedClip{a, Rational{2}}) && both(0, {10, 60}) && both(1, {115, 125}));
    CHECK(f.clips(1)[0].speed == Rational{2} && f.clips(0)[0].sourceIn == Rational{2} && f.clips(0)[0].sourceIn + sourceSpan(*start, f.clips(0)[0], 50) == end);
    CHECK(undone());
    // A little slower fills the gap first, and pushes only by what is missing.
    CHECK(f.apply(SpeedClip{a, Rational(20, 21)}) && both(0, {10, 115}) && both(1, {115, 125}) && undone());
    CHECK(f.apply(SpeedClip{a, Rational(1, 2)}) && both(0, {10, 210}) && both(1, {210, 220}) && both(2, {235, 245}) && undone());
    // Backwards at the same speed changes nothing else.
    CHECK(f.apply(SpeedClip{a, Rational{1}, true}) && both(0, {10, 110}) && f.clips(0)[0].reversed && f.clips(0)[0].sourceIn == Rational{2} && undone());
    // A length that is not whole loses less than a frame. Backwards, it is lost where the clip ends.
    CHECK(f.apply(SpeedClip{a, Rational{3}, true}) && both(0, {10, 43}) && f.clips(0)[0].sourceIn + sourceSpan(*start, f.clips(0)[0], 33) == end && undone());
    CHECK(f.apply(SpeedClip{a, Rational{3}}) && both(0, {10, 43}) && f.clips(0)[0].sourceIn == Rational{2} && undone());
    // The pitch belongs to the sound, and can change without the speed.
    CHECK(f.apply(SpeedClip{a, Rational{2}, false, true}) && !f.clips(0)[0].levels.keepPitch && f.clips(1)[0].levels.keepPitch);
    const auto kept = f.session.snapshot();
    CHECK(f.apply(SpeedClip{a, Rational{2}, false, false}) && !f.clips(1)[0].levels.keepPitch && f.clips(1)[0].frames == kept->tracks[1]->clips[0].frames);
    CHECK(digest(*kept) != digest(*f.session.snapshot()) && f.session.undo(f.session.revision()) && f.apply(SpeedClip{a, Rational{3}}) && f.clips(1)[0].levels.keepPitch);
    CHECK(f.session.undo(f.session.revision()) && undone());
    rejected(f, SpeedClip{a, Rational{0}}, Error::InvalidArgument);
    rejected(f, SpeedClip{a, Rational{101}}, Error::EmptyClip);
    rejected(f, SpeedClip{{999}, Rational{2}}, Error::UnknownClip);
    // Fades that no longer fit are shortened.
    CHECK(f.apply(PlaceClip{a, {}, Levels{Rational{1}, 30, 40}}) && f.apply(SpeedClip{a, Rational{2}}));
    CHECK(f.clips(0)[0].levels == (Levels{Rational{1}, 30, 20}));

    // The sound starts later and ends later than its picture, and stays in sync.
    Fixture g;
    const LinkId link = g.session.newLink();
    const auto source = [&](std::int64_t frame) { return Rational{5} + Rational(frame * 1001, 30000); };
    const auto made = g.apply(std::vector<InsertClip>{{g.video, {{}, link, g.asset, {100, 200}, source(0), Rational{1}, false}},
                                                      {g.audio, {{}, link, g.asset, {111, 231}, source(11), Rational{1}, false}}});
    for (const bool backwards : {false, true})
        for (const Rational& speed : {Rational{1}, Rational{2}, Rational(3, 4), Rational(7, 3)}) {
            CHECK(g.apply(SpeedClip{made->clips[0].after->id, speed, backwards}));
            const Clip picture = g.clips(0)[0], sound = g.clips(1)[0];
            CHECK(picture.frames.start == 100 && sound.speed == speed && sound.reversed == backwards && picture.link == sound.link);
            const auto moment = [&](const Clip& clip, std::int64_t frame) {
                return clip.sourceIn + sourceSpan(*g.session.snapshot(), clip, clip.reversed ? clip.frames.end - frame : frame - clip.frames.start);
            };
            CHECK(moment(picture, 120) == moment(sound, 120));
            CHECK(g.session.undo(g.session.revision()));
        }

    // Linked clips with different speeds change by the same factor.
    Fixture h;
    const LinkId uneven = h.session.newLink();
    const auto two = h.apply(std::vector<InsertClip>{{h.video, {{}, uneven, h.asset, {0, 60}, Rational{0}, Rational{2}, false}},
                                                     {h.audio, {{}, uneven, h.asset, {0, 60}, Rational{0}, Rational{1}, true}}});
    CHECK(h.apply(SpeedClip{two->clips[0].after->id, Rational{6}, true}));
    CHECK(h.clips(0)[0].speed == Rational{6} && h.clips(1)[0].speed == Rational{3} && h.clips(0)[0].reversed && !h.clips(1)[0].reversed);
    CHECK(h.clips(0)[0].frames == (Range{0, 20}) && h.clips(1)[0].frames == (Range{0, 20}));
}

void holdsAPicture() {
    Fixture f;
    const TrackId music = f.session.addTrack(TrackKind::Audio);
    const ClipId a = f.pair({10, 110}, Rational{2});
    f.pair({115, 125}, Rational{0});
    CHECK(f.apply(std::vector<InsertClip>{{music, {{}, {}, f.asset, {0, 160}, Rational{0}, Rational{1}, false}}}));
    const auto start = f.session.snapshot();
    const auto undone = [&] { return f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *start); };
    const Clip whole = f.clips(0)[0];
    const auto shows = [&](const Clip& clip, std::int64_t frame) { return pictureTime(*start, clip, frame); };

    // Three pictures and three sounds, and silence under the one that stands still.
    CHECK(f.apply(FreezeFrame{a, 40, 60}));
    const auto pictures = f.clips(0), sounds = f.clips(1);
    CHECK(pictures.size() == 4 && sounds.size() == 3 && f.clips(2)[0].frames == (Range{0, 160}));
    CHECK(pictures[0].frames == (Range{10, 40}) && pictures[1].frames == (Range{40, 100}) && pictures[2].frames == (Range{100, 170}) && pictures[3].frames == (Range{175, 185}));
    CHECK(sounds[0].frames == (Range{10, 40}) && sounds[1].frames == (Range{100, 170}) && sounds[2].frames == (Range{175, 185}));
    CHECK(held(pictures[1]) && !pictures[1].link && !held(pictures[0]) && pictures[0].link == sounds[0].link && pictures[2].link == sounds[1].link && pictures[0].link != pictures[2].link);
    // It is the picture that was there, and the clip goes on with the same one.
    const Rational moment = shows(whole, 40), little(1, 10000);
    for (const std::int64_t frame : {40, 70, 99}) CHECK(shows(pictures[1], frame) >= moment && shows(pictures[1], frame) < moment + little);
    CHECK(shows(pictures[0], 39) == shows(whole, 39) && shows(pictures[2], 100) == moment);
    // Longer and shorter, and what follows goes with it.
    const ClipId still = pictures[1].id;
    CHECK(f.apply(HoldClip{still, 90}) && f.clips(0)[1].frames == (Range{40, 130}) && f.clips(0)[2].frames == (Range{130, 200}) && f.clips(1)[1].frames == (Range{130, 200}) && f.clips(0)[3].frames.start == 205);
    CHECK(f.apply(HoldClip{still, 1}) && f.clips(0)[1].frames == (Range{40, 41}) && f.clips(0)[2].frames == (Range{41, 111}) && f.clips(1)[2].frames == (Range{116, 126}));
    rejected(f, HoldClip{still, 0}, Error::InvalidArgument);
    rejected(f, HoldClip{a, 10}, Error::InvalidArgument);
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()) && undone());

    // Also from the sound, backwards, and at another speed.
    CHECK(f.apply(FreezeFrame{start->tracks[1]->clips[0].id, 40, 5}) && f.clips(0).size() == 4 && undone());
    for (const Rational& speed : {Rational{1}, Rational{2}, Rational(1, 2)})
        for (const bool backwards : {false, true}) {
            CHECK(f.apply(SpeedClip{a, speed, backwards}));
            const Clip other = f.clips(0)[0];
            CHECK(f.apply(FreezeFrame{a, 30, 50}) && f.clips(0)[1].frames == (Range{30, 80}));
            const Rational off = shows(f.clips(0)[1], 79) - shows(other, 30);
            CHECK(off >= Rational{0} && off < little && f.session.undo(f.session.revision()) && undone());
        }
    // It keeps the look of its moment, without the path that led there.
    Placement large;
    large.scale = Rational{3};
    CHECK(f.apply(PlaceClip{a, {}, {}, {{shows(whole, 20), {}}, {shows(whole, 60), large}}}));
    CHECK(f.apply(FreezeFrame{a, 40, 5}) && f.clips(0)[1].path.empty() && f.clips(0)[1].placement.scale == Rational{2} && !f.clips(0)[2].path.empty());
    CHECK(f.session.undo(f.session.revision()) && undone());

    rejected(f, FreezeFrame{a, 10, 5}, Error::NoEditPoint);
    rejected(f, FreezeFrame{a, 110, 5}, Error::NoEditPoint);
    rejected(f, FreezeFrame{a, 40, 0}, Error::InvalidArgument);
    rejected(f, FreezeFrame{f.clips(2)[0].id, 40, 5}, Error::NoEditPoint);
}

void rejectionsChangeNothing() {
    Fixture f;
    const ClipId a = f.pair({0, 50}, Rational{0});
    const ClipId b = f.pair({50, 100}, Rational{10});
    rejected(f, MoveClip{a, 1}, Error::Overlap);
    rejected(f, MoveClip{a, -1}, Error::BeforeStart);
    rejected(f, TrimHead{a, 50}, Error::EmptyClip);
    rejected(f, SplitClip{a, 50}, Error::NoEditPoint);
    rejected(f, RollTail{b, 1}, Error::NoEditPoint);
    rejected(f, SlipClip{a, Rational{-2}}, Error::OutsideSource);
    rejected(f, SlipClip{a, Rational{99}}, Error::OutsideSource);
    rejected(f, RemoveClip{{999}}, Error::UnknownClip);
    rejected(f, MoveClip{b, std::numeric_limits<std::int64_t>::max()}, Error::Overflow);
    rejected(f, SlipClip{a, Rational(1, std::numeric_limits<std::int64_t>::max())}, Error::Overflow);
    rejected(f, std::vector<InsertClip>{}, Error::InvalidArgument);
    const Clip good{{}, {}, f.asset, {200, 210}, Rational{0}, Rational{1}, false};
    Clip bad = good;
    bad.asset = {999};
    rejected(f, std::vector<InsertClip>{{f.video, good}, {f.audio, bad}}, Error::UnknownAsset);
    rejected(f, std::vector<InsertClip>{{f.video, good}, {{999}, good}}, Error::UnknownTrack);
    bad = good;
    bad.speed = Rational{0};
    rejected(f, std::vector<InsertClip>{{f.video, bad}}, Error::InvalidArgument);
    bad = good;
    bad.link = {999};
    rejected(f, std::vector<InsertClip>{{f.video, bad}}, Error::InvalidArgument);

    // A lock on the sound track protects the whole linked pair.
    CHECK(f.session.setState(f.audio, {.locked = true}));
    rejected(f, MoveClip{b, 5}, Error::LockedTrack);
    CHECK(f.session.undo(f.session.revision()).error() == Error::LockedTrack);
    CHECK(f.session.setState(f.audio, {}));

    const auto stale = f.session.revision();
    CHECK(f.apply(MoveClip{b, 5}));
    CHECK(f.session.apply(stale, MoveClip{b, 5}).error() == Error::StaleRevision);
    CHECK(f.session.undo(stale).error() == Error::StaleRevision);
    CHECK(f.session.redo(f.session.revision()).error() == Error::NothingToRedo);
}

void rollKeepsBothSidesLinked() {
    Fixture f;
    const ClipId a = f.pair({0, 50}, Rational{0});
    f.pair({50, 100}, Rational{10});
    const auto result = f.apply(RollTail{a, 5});
    CHECK(result && result->clips.size() == 4 && result->dirty == std::vector<Range>({{0, 100}}));
    for (const std::size_t track : {0u, 1u}) {
        CHECK(f.clips(track)[0].frames.end == 55 && f.clips(track)[1].frames.start == 55);
        CHECK(f.clips(track)[1].sourceIn == Rational{10} + Rational(5 * 1001, 30000));
    }
    // The next clip is linked to sound that does not follow this one.
    const Clip alone{{}, {}, f.asset, {100, 120}, Rational{0}, Rational{1}, false};
    const auto single = f.apply(std::vector<InsertClip>{{f.video, alone}});
    CHECK(single);
    const LinkId link = f.session.newLink();
    Clip picture{{}, link, f.asset, {120, 140}, Rational{5}, Rational{1}, false};
    Clip sound = picture;
    sound.frames = {130, 150};
    CHECK(f.apply(std::vector<InsertClip>{{f.video, picture}, {f.audio, sound}}));
    rejected(f, RollTail{single->clips[0].after->id, 2}, Error::BrokenLink);
}

void volumeLines() {
    Fixture f;
    const ClipId picture = f.pair({10, 40}, Rational{2}), sound = f.clips(1)[0].id;
    const auto clip = [&](std::size_t i = 0) -> const Clip& { return f.clips(1)[i]; };
    const auto put = [&](std::int64_t frame, const Rational& volume) {
        Levels levels = clip().levels;
        levels.line = withVolume(*f.session.snapshot(), clip(), frame, volume);
        return f.apply(PlaceClip{sound, {}, levels});
    };
    const auto at = [&](double frame, std::size_t i = 0) { return along(volumeLine(clip(i)), sourceAt(*f.session.snapshot(), clip(i), frame - static_cast<double>(clip(i).frames.start))); };
    const auto is = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    CHECK(at(12) == 1 && put(30, Rational{2}) && is(at(12), 2) && put(20, Rational(1, 2)));
    // Points lie in the middle of a frame, and the volume stands still outside them.
    CHECK(clip().levels.line.size() == 2 && is(at(20.5), .5) && is(at(25.5), 1.25) && is(at(30.5), 2) && is(at(10), .5) && is(at(40), 2));
    CHECK(frameOf(*f.session.snapshot(), clip(), clip().levels.line[0].at) == 20 && clip().levels.volume == Rational{1});
    CHECK(put(20, Rational{0}) && clip().levels.line.size() == 2 && is(at(20.5), 0) && f.session.undo(f.session.revision()));
    CHECK(withoutVolume(*f.session.snapshot(), clip(), 20).size() == 1 && withoutVolume(*f.session.snapshot(), clip(), 21).size() == 2);
    // It belongs to the file, so a cut, a trim and another speed keep it at the same words.
    CHECK(f.apply(SplitClip{picture, 25}) && f.clips(1).size() == 2 && is(at(25.5, 1), 1.25) && is(at(24.5), 1.1) && f.session.undo(f.session.revision()));
    CHECK(f.apply(TrimHead{picture, 5}) && is(at(20.5), .5) && f.session.undo(f.session.revision()));
    CHECK(f.apply(SpeedClip{picture, Rational{2}}) && is(at(15.25), .5) && is(at(20.25), 2) && f.session.undo(f.session.revision()));
    CHECK(f.apply(SpeedClip{picture, Rational{1}, true}) && is(at(29.5), .5) && is(at(19.5), 2) && is(at(24.5), 1.25));
    CHECK(frameOf(*f.session.snapshot(), clip(), clip().levels.line[0].at) == 29 && f.session.undo(f.session.revision()));

    const auto before = digest(*f.session.snapshot());
    Levels wrong = clip().levels;
    wrong.line[1].volume = Rational{3};
    CHECK(f.apply(PlaceClip{sound, {}, wrong}) && digest(*f.session.snapshot()) != before);
    rejected(f, PlaceClip{picture, {}, wrong}, Error::InvalidArgument); // a picture
    wrong.line[1].volume = Rational{11};
    rejected(f, PlaceClip{sound, {}, wrong}, Error::InvalidArgument);
    wrong.line[1] = wrong.line[0];
    rejected(f, PlaceClip{sound, {}, wrong}, Error::InvalidArgument);
    wrong.line = {{Rational{1000}, Rational{1}}};
    rejected(f, PlaceClip{sound, {}, wrong}, Error::OutsideSource);
}

void slideKeepsTheRest() {
    Fixture f;
    const ClipId first = f.pair({0, 50}, Rational{0}), middle = f.pair({50, 80}, Rational{20}), last = f.pair({80, 120}, Rational{10});
    const auto before = f.session.snapshot();
    const Rational frame(1001, 30000);
    for (const std::int64_t delta : {7, -9}) {
        CHECK(f.apply(SlideClip{middle, delta}));
        for (const std::size_t track : {0u, 1u}) {
            const auto& clips = f.clips(track);
            const auto& old = before->tracks[track]->clips;
            CHECK(clips[0].frames == (Range{0, 50 + delta}) && clips[0].sourceIn == old[0].sourceIn);
            CHECK(clips[1].frames == (Range{50 + delta, 80 + delta}) && clips[1].sourceIn == old[1].sourceIn);
            CHECK(clips[2].frames == (Range{80 + delta, 120}) && clips[2].sourceIn == old[2].sourceIn + frame * Rational{delta});
        }
        CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
    }
    for (const ClipId end : {first, last}) rejected(f, SlideClip{end, 1}, Error::NoEditPoint);
    rejected(f, SlideClip{{999}, 1}, Error::UnknownClip);
    CHECK(!f.apply(SlideClip{middle, 40}) && !f.apply(SlideClip{middle, -50})); // nothing would be left of a neighbor
    // The sound of a neighbor that does not touch would lose its picture.
    const ClipId sound = f.clips(1)[1].id;
    CHECK(f.apply(LinkClips{{middle, sound}, false}) && f.apply(RemoveClip{sound}));
    rejected(f, SlideClip{middle, 1}, Error::BrokenLink);
}

void clipsChangeTracks() {
    Fixture f;
    const TrackId upper = f.session.addTrack(TrackKind::Video);
    const ClipId id = f.pair({0, 50}, Rational{0});
    f.pair({50, 100}, Rational{10});
    const auto before = f.session.snapshot();
    // The sound follows in time, but stays on its track.
    const auto moved = f.apply(MoveClip{id, 100, upper});
    CHECK(moved && moved->clips.size() == 3 && f.clips(0).size() == 1 && f.clips(1).size() == 2);
    CHECK(f.clips(2).size() == 1 && f.clips(2)[0].id == id && (f.clips(2)[0].frames == Range{100, 150}));
    CHECK(f.clips(1)[1].link == f.clips(2)[0].link && f.clips(1)[1].frames == f.clips(2)[0].frames);
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
    CHECK(f.apply(MoveClip{id, 0, upper}) && f.clips(2)[0].frames == (Range{0, 50}));
    CHECK(f.apply(MoveClip{id, 5, upper}).error() == Error::Overlap); // its sound would hit the next one
    CHECK(f.apply(MoveClip{id, 0, f.video}));
    CHECK(equal(*f.session.snapshot(), *before));
    rejected(f, MoveClip{id, 0, f.audio}, Error::InvalidArgument);
    rejected(f, MoveClip{id, 0, {999}}, Error::UnknownTrack);
    CHECK(f.session.setState(upper, {.locked = true}));
    rejected(f, MoveClip{id, 0, upper}, Error::LockedTrack);
}

void placementBelongsToOnePicture() {
    Fixture f;
    const ClipId id = f.pair({0, 50}, Rational{0});
    const auto before = f.session.snapshot();
    Placement corner;
    corner.x = Rational(1, 3);
    corner.y = Rational(-1, 3);
    corner.scale = Rational(1, 4);
    corner.left = corner.right = Rational(1, 8);
    corner.opacity = Rational(1, 2);
    const auto placed = f.apply(PlaceClip{id, corner});
    CHECK(placed && placed->clips.size() == 1 && placed->dirty == std::vector<Range>({{0, 50}}));
    CHECK(f.clips(0)[0].placement == corner && f.clips(1)[0].placement == Placement{});
    std::vector<std::uint64_t> seen{digest(*f.session.snapshot())};
    for (Rational Placement::* field : {&Placement::x, &Placement::y, &Placement::scale, &Placement::left, &Placement::top,
                                        &Placement::right, &Placement::bottom, &Placement::opacity}) {
        Placement other = corner;
        other.*field = Rational(1, 5);
        CHECK(f.apply(PlaceClip{id, other}));
        const auto value = digest(*f.session.snapshot());
        CHECK(std::find(seen.begin(), seen.end(), value) == seen.end());
        seen.push_back(value);
        CHECK(f.session.undo(f.session.revision()));
    }
    CHECK(f.apply(SplitClip{id, 20}) && f.clips(0)[0].placement == corner && f.clips(0)[1].placement == corner);
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()));
    CHECK(equal(*f.session.snapshot(), *before));

    rejected(f, PlaceClip{f.clips(1)[0].id, corner}, Error::InvalidArgument); // sound
    rejected(f, PlaceClip{{999}, corner}, Error::UnknownClip);
    const auto refused = [&](auto change) {
        Placement bad;
        change(bad);
        rejected(f, PlaceClip{id, bad}, Error::InvalidArgument);
    };
    refused([](Placement& p) { p.scale = Rational{0}; });
    refused([](Placement& p) { p.scale = Rational{101}; });
    refused([](Placement& p) { p.x = Rational{101}; });
    refused([](Placement& p) { p.y = Rational{-101}; });
    refused([](Placement& p) { p.left = Rational(-1, 2); });
    refused([](Placement& p) { p.left = p.right = Rational(1, 2); }); // nothing left to show
    refused([](Placement& p) { p.top = p.bottom = Rational(1, 2); });
    refused([](Placement& p) { p.opacity = Rational(3, 2); });
    refused([](Placement& p) { p.opacity = Rational(-1, 2); });
    CHECK(f.session.setState(f.video, {.locked = true}));
    rejected(f, PlaceClip{id, corner}, Error::LockedTrack);
}

void pathsBelongToTheSource() {
    Fixture f;
    const ClipId id = f.pair({0, 50}, Rational{1});
    const auto clip = [&](std::size_t i = 0) { return f.clips(0)[i]; };
    const auto look = [&](std::int64_t frame, std::size_t i = 0) { return posed(*f.session.snapshot(), clip(i), frame).placement; };
    Placement from, to;
    from.x = Rational(-1, 4);
    to.x = Rational(1, 4);
    to.scale = Rational{3};
    to.left = Rational(1, 2);
    const auto put = [&](std::int64_t frame, const Placement& place) {
        return f.apply(PlaceClip{id, clip().placement, {}, withPose(*f.session.snapshot(), clip(), frame, place, {})});
    };
    const auto before = f.session.snapshot();
    CHECK(look(7) == Placement{} && put(30, to) && look(0) == to && look(49) == to);
    CHECK(put(10, from) && clip().path.size() == 2 && clip().placement == from && f.clips(1)[0].path.empty());
    // Exact at the points, still outside them and even between them.
    CHECK(look(0) == from && look(10) == from && look(30) == to && look(49) == to);
    const Placement half = look(20);
    CHECK(half.x == Rational{0} && half.scale == Rational{2} && half.left == Rational(1, 4) && half.opacity == Rational{1} && half.y == Rational{0});
    // A second point on a frame replaces the first.
    CHECK(put(30, from) && clip().path.size() == 2 && look(20) == from && f.session.undo(f.session.revision()) && look(30) == to);
    CHECK(frameOf(*f.session.snapshot(), clip(), clip().path[0].at) == 10 && frameOf(*f.session.snapshot(), clip(), clip().path[1].at) == 30);
    std::vector<Placement> all;
    for (std::int64_t i = 0; i < 50; ++i) all.push_back(look(i));
    const auto moved = f.session.snapshot();
    // Every edit keeps the look of each picture.
    CHECK(f.apply(SplitClip{id, 20}) && clip(0).path == clip(1).path);
    for (std::int64_t i = 0; i < 50; ++i) CHECK(look(i, i < 20 ? 0 : 1) == all[static_cast<std::size_t>(i)]);
    CHECK(f.session.undo(f.session.revision()) && f.apply(TrimHead{id, 15}) && f.apply(TrimTail{id, -25}) && f.apply(MoveClip{id, 100}));
    for (std::int64_t i = 15; i < 25; ++i) CHECK(look(i + 100) == all[static_cast<std::size_t>(i)]);
    // Trimmed away, the points still shape what is left, and come back with it.
    CHECK(clip().path.size() == 2 && f.apply(MoveClip{id, -100}) && f.apply(TrimHead{id, -15}) && look(10) == from);
    while (!equal(*f.session.snapshot(), *moved)) CHECK(f.session.undo(f.session.revision()));
    CHECK(f.apply(SpeedClip{id, Rational{1}, true}));
    for (std::int64_t i = 0; i < 50; ++i) CHECK(look(49 - i) == all[static_cast<std::size_t>(i)]);
    CHECK(frameOf(*f.session.snapshot(), clip(), clip().path[0].at) == 39 && put(39, to) && clip().path.size() == 2 && look(39) == to);
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()) && f.apply(SpeedClip{id, Rational{2}}));
    CHECK(clip().frames.end == 25 && look(4) == from && look(16) == to && look(10).x > from.x && look(10).x < to.x);
    CHECK(put(5, to) && clip().path.size() == 2 && f.session.undo(f.session.revision())); // the old point lies inside this frame
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *moved));
    // Without one point, and without a path.
    CHECK(withoutPose(*moved, clip(), 11).size() == 2 && withoutPose(*moved, clip(), 10).size() == 1);
    CHECK(f.apply(PlaceClip{id, to}) && clip().path.empty() && look(10) == to && f.session.undo(f.session.revision()));
    CHECK(digest(*moved) != digest(*before));
    // A smooth one leaves and arrives gently, with the same points and the same middle.
    CHECK(f.apply(SmoothClip{id}) && clip().smooth && look(10) == from && look(20) == half && look(30) == to && look(0) == from);
    // Values between points are rounded down to a multiple of this step.
    const auto close = [](const Rational& value, const Rational& want) { return value <= want && want - value <= Rational(1, 1 << 20); };
    CHECK(close(look(15).x, Rational(-11, 64)) && close(look(25).x, Rational(11, 64)) && digest(*f.session.snapshot()) != digest(*moved));
    CHECK(f.apply(SplitClip{id, 15}) && close(look(15, 1).x, Rational(-11, 64)) && f.session.undo(f.session.revision()));
    CHECK(put(40, from) && clip().smooth && f.session.undo(f.session.revision())); // another point changes nothing
    CHECK(f.apply(PlaceClip{id, to}) && !clip().smooth && f.session.undo(f.session.revision()) && f.apply(SmoothClip{id, false}));
    CHECK(close(look(15).x, Rational(-1, 8)) && f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()));
    CHECK(!f.apply(SmoothClip{f.clips(1)[0].id}) && equal(*f.session.snapshot(), *moved)); // no path

    const auto refused = [&](auto change) {
        std::vector<Pose> bad = clip().path;
        change(bad);
        CHECK(!f.apply(PlaceClip{id, from, {}, bad}) && equal(*f.session.snapshot(), *moved));
    };
    refused([](auto& path) { std::swap(path[0], path[1]); });
    refused([](auto& path) { path[1].at = path[0].at; });
    refused([](auto& path) { path[1].at = Rational{1'000'000}; });
    refused([](auto& path) { path[1].placement.scale = Rational{0}; });
    refused([](auto& path) { path[1].width = path[1].height = Rational(1, 2); }); // no cover
    refused([](auto& path) { path.assign(10'001, path[0]); });
    CHECK(!f.apply(PlaceClip{f.clips(1)[0].id, {}, {}, clip().path})); // sound

    // A cover also changes its size, and keeps its blur.
    Clip box{{}, {}, f.asset, {60, 100}, Rational{1}, Rational{1}, false};
    box.cover = {Rational(1, 2), Rational(1, 2), Rational(1, 20)};
    const auto added = f.apply(std::vector<InsertClip>{{f.video, box}});
    CHECK(added);
    const ClipId hidden = added->clips[0].after->id;
    const auto grow = [&](std::int64_t frame, Cover cover, Placement place) {
        return f.apply(CoverClip{hidden, clip(1).placement, clip(1).cover, withPose(*f.session.snapshot(), clip(1), frame, place, cover)});
    };
    Placement right;
    right.x = Rational(1, 4);
    CHECK(grow(70, box.cover, {}) && grow(90, {Rational{1}, Rational(1, 4), box.cover.blur}, right));
    CHECK(posed(*f.session.snapshot(), clip(1), 80).cover == (Cover{Rational(3, 4), Rational(3, 8), Rational(1, 20)}));
    CHECK(posed(*f.session.snapshot(), clip(1), 80).placement.x == Rational(1, 8) && clip(1).cover == box.cover);
    // Values without an exact binary form come back unchanged.
    right.y = Rational(9, 10);
    CHECK(grow(80, {Rational(9, 10), Rational(1, 7), box.cover.blur}, right) && posed(*f.session.snapshot(), clip(1), 80).placement == right);
    CHECK(posed(*f.session.snapshot(), clip(1), 80).cover == (Cover{Rational(9, 10), Rational(1, 7), box.cover.blur}));
    CHECK(!grow(95, {Rational{1}, Rational{0}, {}}, {}) && !grow(95, {Rational{3}, Rational{1}, {}}, {}) && !grow(95, box.cover, to));
}

void colorsBelongToPictures() {
    Fixture f;
    const ClipId first = f.pair({0, 50}, Rational{0}), second = f.pair({50, 90}, Rational{0});
    const auto before = f.session.snapshot();
    const Grade grade{Rational(1, 2), Rational{-1}, Rational{1}, Rational(-1, 3), Rational(1, 2), Rational{1}, Rational(1, 5), Rational(-1, 5)};
    CHECK(f.apply(SetGrade{{first, second}, grade}) && f.clips(0)[0].grade == grade && f.clips(0)[1].grade == grade && digest(*f.session.snapshot()) != digest(*before));
    CHECK(f.apply(SplitClip{first, 20}) && f.clips(0)[1].grade == grade && f.session.undo(f.session.revision()));
    CHECK(!f.apply(SetGrade{{first}, grade}) && !f.apply(SetGrade{{f.clips(1)[0].id}, grade})); // already so, and a sound
    for (const auto field : {&Grade::brightness, &Grade::contrast, &Grade::saturation, &Grade::warmth, &Grade::shadows, &Grade::highlights})
        for (const std::int64_t value : {-2, 2}) {
            Grade bad;
            bad.*field = Rational{value};
            CHECK(!f.apply(SetGrade{{first}, bad}));
        }
    for (const auto field : {&Grade::brightness, &Grade::contrast, &Grade::saturation, &Grade::warmth, &Grade::noGreen, &Grade::noBlue, &Grade::shadows, &Grade::highlights}) {
        const auto old = digest(*f.session.snapshot());
        Grade other = grade;
        other.*field = Rational(1, 7);
        CHECK(f.apply(SetGrade{{first}, other}) && digest(*f.session.snapshot()) != old && f.session.undo(f.session.revision()));
    }
    for (const auto field : {&Grade::noGreen, &Grade::noBlue})
        for (const Rational& value : {Rational(-1, 100), Rational(101, 100)}) {
            Grade bad;
            bad.*field = value;
            CHECK(!f.apply(SetGrade{{first}, bad}));
        }
    { // Curves
        const auto bent = [&](std::size_t which, std::vector<CurvePoint> points) {
            Grade other = grade;
            other.curves[which] = std::move(points);
            return other;
        };
        const auto at = [](int from, int to) { return CurvePoint{Rational(from, 100), Rational(to, 100)}; };
        std::vector<std::uint64_t> seen{digest(*f.session.snapshot())};
        for (std::size_t which = 0; which < 4; ++which)
            for (const auto& points : {std::vector{at(0, 0), at(100, 100)}, std::vector{at(0, 0), at(100, 90)}, std::vector{at(0, 0), at(50, 50), at(100, 100)}, std::vector{at(10, 100), at(100, 0)}}) {
                CHECK(f.apply(SetGrade{{first}, bent(which, points)}) && f.clips(0)[0].grade.curves[which] == points);
                seen.push_back(digest(*f.session.snapshot()));
                CHECK(f.session.undo(f.session.revision()));
            }
        std::ranges::sort(seen);
        CHECK(std::ranges::adjacent_find(seen) == seen.end());
        std::vector<CurvePoint> many;
        for (int i = 0; i <= 16; ++i) many.push_back(at(i, i));
        for (const auto& points : {std::vector{at(50, 50)}, std::vector{at(50, 0), at(50, 100)}, std::vector{at(60, 0), at(50, 100)}, std::vector{at(-1, 0), at(50, 100)},
                                   std::vector{at(0, 0), at(101, 100)}, std::vector{at(0, -1), at(50, 100)}, std::vector{at(0, 0), at(50, 101)}, many})
            CHECK(!f.apply(SetGrade{{first}, bent(2, points)}));
        many.pop_back();
        CHECK(f.apply(SetGrade{{first}, bent(2, many)}) && f.session.undo(f.session.revision()));
    }
    { // A look, for the same clips as a grade.
        const auto old = f.session.snapshot();
        const Look look{"Warm film.cube", Rational(1, 2)};
        CHECK(f.apply(SetLook{{first, second}, look}) && f.clips(0)[0].look == look && f.clips(0)[0].grade == grade && digest(*f.session.snapshot()) != digest(*old));
        const auto half = digest(*f.session.snapshot());
        CHECK(f.apply(SplitClip{first, 20}) && f.clips(0)[1].look == look && f.session.undo(f.session.revision()));
        CHECK(!f.apply(SetLook{{first}, look}) && !f.apply(SetLook{{f.clips(1)[0].id}, look}));
        for (const Look& bad : {Look{"", Rational{1}}, Look{"a.cube", {}}, Look{"a.cube", Rational(-1, 2)}, Look{"a.cube", Rational(101, 100)}, Look{"../a.cube", Rational{1}}, Look{"b\\a.cube", Rational{1}},
                                Look{"C:a.cube", Rational{1}}, Look{"..", Rational{1}}, Look{"a\n.cube", Rational{1}}, Look{std::string(256, 'a'), Rational{1}}})
            CHECK(!f.apply(SetLook{{first}, bad}));
        CHECK(f.apply(SetLook{{first, second}, {look.file, Rational{1}}}) && digest(*f.session.snapshot()) != half);
        CHECK(f.apply(SetLook{{first, second}, {}}) && equal(*f.session.snapshot(), *old));
        for (int i = 0; i < 3; ++i) CHECK(f.session.undo(f.session.revision()));
        CHECK(equal(*f.session.snapshot(), *old));
    }
    // How a picture follows the one before it. The second part of a cut follows without it.
    const auto uncut = f.session.snapshot();
    CHECK(f.apply(SetCrossing{second, Crossing::PushUp}) && f.clips(0)[1].crossing == Crossing::PushUp && f.clips(1)[1].crossing == Crossing::Mix && digest(*f.session.snapshot()) != digest(*uncut));
    const std::int64_t inside = (f.clips(0)[1].frames.start + f.clips(0)[1].frames.end) / 2;
    CHECK(f.apply(SplitClip{second, inside}) && f.clips(0)[1].crossing == Crossing::PushUp && f.clips(0)[2].crossing == Crossing::Mix && f.session.undo(f.session.revision()));
    CHECK(!f.apply(SetCrossing{second, Crossing::PushUp}) && !f.apply(SetCrossing{second, static_cast<Crossing>(9)}) && !f.apply(SetCrossing{second, static_cast<Crossing>(-1)}));
    CHECK(!f.apply(SetCrossing{f.clips(1)[1].id, Crossing::WipeLeft}) && !f.apply(SetCrossing{{999}, Crossing::WipeLeft}));
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *uncut));
    CHECK(f.apply(MirrorClips{{second}, true}) && digest(*f.session.snapshot()) != digest(*uncut) && f.session.undo(f.session.revision()));
    // An edge only fits a picture from a file, and both parts of a cut keep it.
    const Edge round{Rational(1, 2), Rational(1, 50), 0xff8800};
    CHECK(f.apply(SetEdge{{second}, round}) && f.clips(0)[1].edge == round && f.clips(0)[0].edge == Edge{});
    std::set<std::uint64_t> digests{digest(*uncut), digest(*f.session.snapshot())};
    CHECK(f.apply(SplitClip{second, inside}) && f.clips(0)[1].edge == round && f.clips(0)[2].edge == round && f.session.undo(f.session.revision()));
    for (const Edge& other : {Edge{Rational(1, 3), Rational(1, 50), 0xff8800}, Edge{Rational(1, 2), Rational(1, 51), 0xff8800}, Edge{Rational(1, 2), Rational(1, 50), 0xff8801}}) {
        CHECK(f.apply(SetEdge{{second}, other}));
        digests.insert(digest(*f.session.snapshot()));
        CHECK(f.session.undo(f.session.revision()));
    }
    CHECK(digests.size() == 5);
    for (const Edge& bad : {Edge{Rational{-1}}, Edge{Rational(11, 10)}, Edge{Rational{0}, Rational{-1}}, Edge{Rational{0}, Rational(3, 5)}, Edge{Rational{0}, Rational{0}, 0x1000000}}) CHECK(!f.apply(SetEdge{{second}, bad}));
    CHECK(!f.apply(SetEdge{{f.clips(1)[1].id}, round}) && f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *uncut));
    // Left and right change places, and the same part of the picture stays visible.
    {
        const auto old = f.session.snapshot();
        Placement place;
        place.left = Rational(1, 4);
        place.turn = Rational(451, 10);
        Placement later = place;
        later.right = Rational(1, 5);
        later.turn = Rational{0};
        const Clip still = f.clips(0)[1];
        CHECK(f.apply(PlaceClip{second, place, {}, {{still.sourceIn, place}, {still.sourceIn + Rational{1}, later}}}));
        const auto placed = f.session.snapshot();
        CHECK(f.apply(MirrorClips{{second}, true}));
        const Clip swapped = f.clips(0)[1];
        CHECK(swapped.mirrored && swapped.placement.left == Rational{0} && swapped.placement.right == Rational(1, 4) && swapped.placement.turn == place.turn);
        CHECK(swapped.path.size() == 2 && swapped.path[1].placement.left == Rational(1, 5) && swapped.path[1].placement.right == Rational(1, 4) && digest(*f.session.snapshot()) != digest(*placed));
        CHECK(!f.apply(MirrorClips{{second}, true}) && !f.apply(MirrorClips{{f.clips(1)[1].id}, true}));
        CHECK(f.apply(MirrorClips{{second}, false}) && equal(*f.session.snapshot(), *placed));
        for (int i = 0; i < 2; ++i) CHECK(f.session.undo(f.session.revision()));
        // A turn also moves between two points.
        const Clip moving = posed(*placed, f.clips(0)[1], f.clips(0)[1].frames.start + 5);
        CHECK(moving.placement.turn > Rational{0} && moving.placement.turn < place.turn);
        place.turn = Rational{3601};
        CHECK(!f.apply(PlaceClip{second, place}));
        place.turn = Rational{-3601};
        CHECK(!f.apply(PlaceClip{second, place}));
        CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *old));
    }
    // A blend also fits a text, but not a sound or a cover.
    const auto plain = f.session.snapshot();
    CHECK(f.apply(SetBlend{{first, second}, Blend::Screen}) && f.clips(0)[1].blend == Blend::Screen && digest(*f.session.snapshot()) != digest(*plain));
    CHECK(f.apply(SplitClip{first, 20}) && f.clips(0)[1].blend == Blend::Screen && f.session.undo(f.session.revision()));
    CHECK(!f.apply(SetBlend{{first}, Blend::Screen}) && !f.apply(SetBlend{{f.clips(1)[0].id}, Blend::Screen}));
    CHECK(!f.apply(SetBlend{{first}, static_cast<Blend>(5)}) && !f.apply(SetBlend{{first}, static_cast<Blend>(-1)}));
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *plain));
    Clip hiding{{}, {}, f.asset, {100, 120}, Rational{0}, Rational{1}, false};
    hiding.cover = {Rational(1, 3), Rational(1, 3), Rational{0}};
    const auto hidden = f.apply(std::vector<InsertClip>{{f.video, hiding}});
    CHECK(hidden && !f.apply(SetBlend{{hidden->clips[0].after->id}, Blend::Add}) && f.session.undo(f.session.revision()));
    Clip words{{}, {}, f.asset, {100, 120}, Rational{0}, Rational{1}, false};
    words.text.content = "words";
    const auto added = f.apply(std::vector<InsertClip>{{f.video, words}});
    CHECK(added && f.apply(SetBlend{{added->clips[0].after->id}, Blend::Add}) && f.session.undo(f.session.revision()));
    CHECK(added && !f.apply(SetGrade{{added->clips[0].after->id}, grade}) && f.session.undo(f.session.revision()));
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
}

void severalClipsMoveTogether() {
    Fixture f;
    for (std::int64_t i = 0; i < 5; ++i) f.pair({i * 20, i * 20 + 20}, Rational{0});
    const auto before = f.session.snapshot();
    const auto id = [&](std::size_t track, std::size_t n) { return before->tracks[track]->clips[n].id; };
    const auto frames = [&](std::size_t track) {
        std::vector<Range> all;
        for (const Clip& clip : f.clips(track)) all.push_back(clip.frames);
        return all;
    };
    using Ranges = std::vector<Range>;
    // Neighbors do not block each other, a sound stands for its picture, and naming
    // both of a pair moves them once.
    CHECK(f.apply(MoveClip{id(0, 3), 7, {}, {id(1, 4), id(1, 3)}}));
    for (const std::size_t track : {0u, 1u}) CHECK(frames(track) == (Ranges{{0, 20}, {20, 40}, {40, 60}, {67, 87}, {87, 107}}));
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
    rejected(f, MoveClip{id(0, 1), 5, {}, {id(0, 3)}}, Error::Overlap);
    rejected(f, MoveClip{id(0, 1), 5, {}, {{999}}}, Error::UnknownClip);
    // Without closing, the gaps stay. Closing takes each of them.
    CHECK(f.apply(RemoveClip{id(0, 1), false, {id(0, 3)}}) && frames(1) == (Ranges{{0, 20}, {40, 60}, {80, 100}}));
    CHECK(f.session.undo(f.session.revision()));
    CHECK(f.apply(RemoveClip{id(0, 3), true, {id(1, 1)}}));
    for (const std::size_t track : {0u, 1u}) CHECK(frames(track) == (Ranges{{0, 20}, {20, 40}, {40, 60}}));
    CHECK(f.clips(0)[1].id == id(0, 2) && f.clips(0)[2].id == id(0, 4));
    CHECK(f.session.undo(f.session.revision()));
    CHECK(f.apply(RemoveClip{id(0, 0), true, {id(0, 1), id(0, 2)}}) && frames(0) == (Ranges{{0, 20}, {20, 40}}));
    CHECK(f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
    // A clip that stays on another track limits what is linked to the one after it.
    CHECK(f.apply(RemoveClip{id(0, 1), true}) && f.apply(MoveClip{id(0, 4), 30}));
    const TrackId more = f.session.addTrack(TrackKind::Audio);
    const Clip music{{}, {}, f.asset, {60, 85}, {}, Rational{1}, false}, voice{{}, {}, f.asset, {90, 110}, {}, Rational{1}, false};
    CHECK(f.apply(std::vector<InsertClip>{{more, music}, {more, voice}}) && f.apply(LinkClips{{f.clips(2)[1].id, id(0, 4)}}));
    CHECK(f.apply(RemoveClip{id(0, 0), true, {id(0, 3)}}));
    CHECK(frames(0) == (Ranges{{20, 40}, {85, 105}}) && frames(1) == frames(0) && frames(2) == (Ranges{{60, 85}, {85, 105}}));
}

void linksCanChange() {
    Fixture f;
    const ClipId first = f.pair({0, 20}, Rational{0}), second = f.pair({20, 40}, Rational{0});
    const auto before = f.session.snapshot();
    const TrackId more = f.session.addTrack(TrackKind::Audio);
    CHECK(f.apply(std::vector<InsertClip>{{more, {{}, {}, f.asset, {5, 30}, {}, Rational{1}, false}}}));
    const ClipId voice = f.clips(2)[0].id;
    rejected(f, LinkClips{{first}}, Error::InvalidArgument);         // is linked already
    rejected(f, LinkClips{{voice}}, Error::InvalidArgument);         // alone
    rejected(f, LinkClips{{first, second}}, Error::InvalidArgument); // on one track
    rejected(f, LinkClips{{voice}, false}, Error::InvalidArgument);
    rejected(f, LinkClips{{}}, Error::UnknownClip);
    CHECK(f.apply(LinkClips{{voice, first}}));
    CHECK(f.clips(2)[0].link && f.clips(2)[0].link == f.clips(0)[0].link && f.clips(0)[0].link == f.clips(1)[0].link && f.clips(0)[1] == before->tracks[0]->clips[1]);
    CHECK(f.apply(LinkClips{{f.clips(1)[0].id}, false}));
    for (std::size_t track = 0; track < 3; ++track) CHECK(!f.clips(track)[0].link);
    CHECK(f.apply(RemoveClip{voice}) && f.clips(0).size() == 2);
    CHECK(f.apply(LinkClips{{first, f.clips(1)[0].id}}) && f.apply(MoveClip{second, 5}) && f.apply(MoveClip{first, 3}) && f.clips(1)[0].frames == (Range{3, 23}));
}

void severalSoundsGetOneVolume() {
    Fixture f;
    for (std::int64_t i = 0; i < 3; ++i) f.pair({i * 50, i * 50 + 50}, Rational{0});
    const auto before = f.session.snapshot();
    const ClipId first = f.clips(1)[0].id, third = f.clips(1)[2].id;
    CHECK(f.apply(PlaceClip{first, {}, Levels{Rational{1}, 5, 7}}));
    const auto changed = f.apply(SetVolume{{third, first}, Rational(3, 2)});
    CHECK(changed && changed->clips.size() == 2 && f.clips(1)[0].levels == (Levels{Rational(3, 2), 5, 7}) && f.clips(1)[2].levels.volume == Rational(3, 2));
    CHECK(f.clips(1)[1] == before->tracks[1]->clips[1] && f.clips(0) == before->tracks[0]->clips);
    rejected(f, SetVolume{{first, third}, Rational(3, 2)}, Error::InvalidArgument); // nothing to change
    rejected(f, SetVolume{{}, Rational{1}}, Error::InvalidArgument);
    rejected(f, SetVolume{{first, {999}}, Rational{1}}, Error::UnknownClip);
    rejected(f, SetVolume{{first}, Rational{11}}, Error::InvalidArgument);
    rejected(f, SetVolume{{f.clips(0)[0].id}, Rational{2}}, Error::InvalidArgument); // a picture
    CHECK(f.apply(SetLowCut{{first, third}, 80}) && f.clips(1)[0].levels == (Levels{Rational(3, 2), 5, 7, 0, Rational{0}, 80}) && f.clips(1)[1].levels.lowCut == 0 && f.clips(1)[2].levels.lowCut == 80);
    for (const std::int64_t hz : {-80, 9, 501}) rejected(f, SetLowCut{{first}, hz}, Error::InvalidArgument);
    rejected(f, SetLowCut{{f.clips(0)[0].id}, 80}, Error::InvalidArgument);
    CHECK(f.apply(SetUnder{{first}, 12}) && f.clips(1)[0].levels.under == 12 && f.clips(1)[1].levels.under == 0);
    for (const std::int64_t decibels : {-1, 41}) rejected(f, SetUnder{{first}, decibels}, Error::InvalidArgument);
    rejected(f, SetUnder{{f.clips(0)[0].id}, 12}, Error::InvalidArgument);
    const auto noisy = digest(*f.session.snapshot());
    std::vector spaces{noisy};
    CHECK(f.apply(SetDenoise{{first}, 12}) && f.clips(1)[0].levels.denoise == 12 && f.clips(1)[1].levels.denoise == 0 && digest(*f.session.snapshot()) != noisy);
    for (const std::int64_t decibels : {-1, 41}) rejected(f, SetDenoise{{first}, decibels}, Error::InvalidArgument);
    rejected(f, SetDenoise{{f.clips(0)[0].id}, 12}, Error::InvalidArgument);
    CHECK(f.session.undo(f.session.revision()));
    for (const Tone tone : {Tone{-12, 0, 0}, Tone{0, 12, 0}, Tone{0, 0, 3}}) {
        CHECK(f.apply(SetTone{{first}, tone}) && f.clips(1)[0].levels.tone == tone && f.clips(1)[1].levels.tone == Tone{} && digest(*f.session.snapshot()) != noisy);
        rejected(f, SetTone{{f.clips(0)[0].id}, tone}, Error::InvalidArgument);
        CHECK(f.session.undo(f.session.revision()));
    }
    for (const Space space : {Space{Room::Small, 100}, Space{Room::Hall, 1}, Space{Room::Hall, 2}, Space{Room::Echo, 2}}) {
        CHECK(f.apply(SetSpace{{first}, space}) && f.clips(1)[0].levels.space == space && f.clips(1)[1].levels.space == Space{});
        for (const auto known : spaces) CHECK(known != digest(*f.session.snapshot()));
        spaces.push_back(digest(*f.session.snapshot()));
        rejected(f, SetSpace{{f.clips(0)[0].id}, space}, Error::InvalidArgument);
        CHECK(f.session.undo(f.session.revision()));
    }
    for (const Space space : {Space{Room::Hall, 0}, Space{Room::Hall, -1}, Space{Room::Hall, 101}, Space{static_cast<Room>(3), 5}}) rejected(f, SetSpace{{first}, space}, Error::InvalidArgument);
    for (const Tone tone : {Tone{-13, 0, 0}, Tone{0, 13, 0}, Tone{0, 0, 13}}) rejected(f, SetTone{{first}, tone}, Error::InvalidArgument);
    CHECK(f.session.undo(f.session.revision()));
    CHECK(f.apply(SetEven{{first, third}, Rational(1, 2), Rational{-18}}) && f.clips(1)[2].levels.even == Rational(1, 2) && f.clips(1)[2].levels.usual == Rational{-18} && f.clips(1)[1].levels.even == Rational{0});
    for (const auto& [even, usual] : {std::pair{Rational{2}, Rational{-18}}, {Rational{-1}, Rational{-18}}, {Rational{1}, Rational{1}}, {Rational{1}, Rational{-71}}, {Rational{0}, Rational{-18}}})
        rejected(f, SetEven{{first}, even, usual}, Error::InvalidArgument);
    rejected(f, SetEven{{f.clips(0)[0].id}, Rational{1}, Rational{-18}}, Error::InvalidArgument);
    CHECK(f.apply(SetEven{{first}, Rational{0}, Rational{0}}) && f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()));
    CHECK(f.apply(SetLowCut{{first}, 0}) && f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()));
    CHECK(f.session.undo(f.session.revision()) && f.session.undo(f.session.revision()) && equal(*f.session.snapshot(), *before));
    CHECK(f.session.setState(f.audio, {.locked = true}));
    rejected(f, SetVolume{{first}, Rational{2}}, Error::LockedTrack);
}

void levelsBelongToOneClip() {
    Fixture f;
    const ClipId id = f.pair({0, 50}, Rational{0});
    const auto before = f.session.snapshot();
    const ClipId sound = f.clips(1)[0].id;
    Placement corner;
    corner.x = Rational(1, 3);
    CHECK(f.apply(PlaceClip{id, corner, Levels{Rational{1}, 10, 20}}) && f.apply(PlaceClip{sound, {}, Levels{Rational(1, 2), 30, 20}}));
    CHECK(f.apply(PlaceClip{id, {}}) && f.clips(0)[0].levels == (Levels{Rational{1}, 10, 20})); // unchanged if absent
    CHECK(f.clips(1)[0].levels == (Levels{Rational(1, 2), 30, 20}));
    std::vector<std::uint64_t> seen{digest(*f.session.snapshot())};
    for (const Levels& other : {Levels{Rational(1, 3), 30, 20}, {Rational(1, 2), 29, 20}, {Rational(1, 2), 30, 19}, {Rational(1, 2), 0, 20, 30}}) {
        CHECK(f.apply(PlaceClip{sound, {}, other}));
        const auto value = digest(*f.session.snapshot());
        CHECK(std::find(seen.begin(), seen.end(), value) == seen.end());
        seen.push_back(value);
        CHECK(f.session.undo(f.session.revision()));
    }

    // The share of a fade, at moments in frames.
    const Clip faint = f.clips(0)[0];
    for (const auto& [moment, share] : {std::pair{-1., 0.}, {0., 0.}, {5., .5}, {10., 1.}, {29., 1.}, {30., 1.}, {40., .5}, {50., 0.}, {51., 0.}})
        CHECK(faded(faint, moment) == share);

    // A cut has no fade, and a shorter clip keeps what fits.
    CHECK(f.apply(SplitClip{id, 40}));
    CHECK(f.clips(0)[0].levels == (Levels{Rational{1}, 10, 0}) && f.clips(0)[1].levels == (Levels{Rational{1}, 0, 10}));
    CHECK(f.clips(1)[0].levels == (Levels{Rational(1, 2), 30, 0}) && f.clips(1)[1].levels == (Levels{Rational(1, 2), 0, 10}));
    CHECK(f.session.undo(f.session.revision()));
    CHECK(f.apply(TrimTail{id, -15}) && f.clips(1)[0].levels == (Levels{Rational(1, 2), 30, 5}));
    CHECK(f.apply(TrimHead{id, 10}) && f.clips(1)[0].levels == (Levels{Rational(1, 2), 25, 0}) && f.clips(0)[0].levels == (Levels{Rational{1}, 10, 15}));
    while (f.session.canUndo() && !equal(*f.session.snapshot(), *before)) CHECK(f.session.undo(f.session.revision()));
    CHECK(equal(*f.session.snapshot(), *before));

    rejected(f, PlaceClip{id, {}, Levels{Rational(1, 2), 0, 0}}, Error::InvalidArgument); // a picture has no volume
    rejected(f, PlaceClip{id, {}, Levels{Rational{1}, 0, 0, 0, Rational(1, 2)}}, Error::InvalidArgument); // and no balance
    for (const Rational& bad : {Rational(-11, 10), Rational(11, 10)}) rejected(f, PlaceClip{sound, {}, Levels{Rational{1}, 0, 0, 0, bad}}, Error::InvalidArgument);
    for (const Levels& bad : {Levels{Rational{-1}, 0, 0}, {Rational{11}, 0, 0}, {Rational{1}, -1, 0}, {Rational{1}, 0, -1}, {Rational{1}, 51, 0},
                              {Rational{1}, 0, 51}, {Rational{1}, 25, 26}, {Rational{1}, INT64_MAX, INT64_MAX},
                              {Rational{1}, 0, 0, -1}, {Rational{1}, 0, 0, 51}, {Rational{1}, 0, 26, 25}, {Rational{1}, 1, 0, 1}})
        rejected(f, PlaceClip{sound, {}, bad}, Error::InvalidArgument);
    CHECK(f.apply(PlaceClip{sound, {}, Levels{Rational{0}, 25, 25}}));
}

void crossfadeUsesWhatIsLeft() {
    Fixture f;
    const ClipId id = f.pair({0, 50}, Rational{0});
    CHECK(f.apply(SplitClip{id, 30}));
    const auto shown = [&] { return crossfade(*f.session.snapshot(), &f.clips(0)[0], f.clips(0)[1]); };
    const ClipId second = f.clips(0)[1].id;
    CHECK(shown() == 0);
    CHECK(f.apply(PlaceClip{second, {}, Levels{Rational{1}, 0, 0, 12}}) && shown() == 12);
    // The end of the first clip shows after the cut, so that part changes as well.
    const auto changed = f.apply(PlaceClip{id, {}, Levels{Rational{1}, 5, 0}});
    CHECK(changed && changed->dirty == std::vector<Range>({{0, 42}}) && shown() == 12);
    // Without its place, its neighbor or its source it is a plain cut. The wish stays.
    CHECK(f.apply(PlaceClip{id, {}, Levels{Rational{1}, 0, 5}}) && shown() == 0 && f.session.undo(f.session.revision()));
    CHECK(f.apply(MoveClip{second, 1}) && shown() == 0 && f.clips(0)[1].levels.crossfade == 12);
    CHECK(f.apply(MoveClip{second, -1}) && shown() == 12);
    CHECK(crossfade(*f.session.snapshot(), nullptr, f.clips(0)[1]) == 0);
    Sequence shorter = *f.session.snapshot();
    const Clip first = f.clips(0)[0];
    Asset& asset = shorter.assets.at(first.asset);
    const Rational end = first.sourceIn + sourceSpan(shorter, first, 30);
    for (const auto& [frames, wanted] : {std::pair{0, 0}, {7, 7}, {12, 12}, {13, 12}}) {
        asset.end = end + sourceSpan(shorter, first, frames);
        CHECK(crossfade(shorter, &first, f.clips(0)[1]) == wanted);
    }
    asset.end = end + sourceSpan(shorter, first, 7) - Rational(1, 1000); // not a whole frame
    CHECK(crossfade(shorter, &first, f.clips(0)[1]) == 6);
    Clip backward = first;
    backward.reversed = true;
    backward.sourceIn = asset.start + sourceSpan(shorter, first, 4);
    CHECK(crossfade(shorter, &backward, f.clips(0)[1]) == 4);

    // Only the first half keeps it, and a shorter clip keeps what fits.
    CHECK(f.apply(SplitClip{second, 40}));
    CHECK(f.clips(0)[1].levels.crossfade == 10 && f.clips(0)[2].levels.crossfade == 0);
}

void canvasIsChecked() {
    Sequence sequence;
    CHECK(Session::restore(sequence, 1, 1));
    for (const auto& [width, height] : {std::pair{1921, 1080}, {1920, 0}, {16386, 1080}, {-2, 1080}}) {
        sequence.width = width;
        sequence.height = height;
        CHECK(Session::restore(sequence, 1, 1).error() == Error::InvalidArgument);
    }
    Sequence tall, wide;
    std::swap(tall.width, tall.height);
    CHECK(!equal(tall, wide) && digest(tall) != digest(wide));
}

void hundredEditsUndoExactly() {
    Fixture f;
    for (std::int64_t i = 0; i < 20; ++i) f.pair({i * 50, i * 50 + 40}, Rational{i}, i % 3 == 0);
    const auto start = f.session.snapshot();
    std::vector<std::uint64_t> digests;
    for (std::size_t i = 0; i < 100; ++i) {
        digests.push_back(digest(*f.session.snapshot()));
        const auto clips = f.clips(0);
        const Clip& clip = clips[(i * 7) % clips.size()];
        Command command = MoveClip{clip.id, i % 2 ? 1 : -1};
        if (i % 4 == 1) command = SplitClip{clip.id, clip.frames.start + 1 + std::int64_t(i % 3)};
        if (i % 4 == 2) command = SlipClip{clip.id, Rational(1, 7)};
        if (i % 4 == 3) command = TrimTail{clip.id, -1};
        if (!f.apply(command)) CHECK(f.apply(SlipClip{clip.id, Rational(1, 1000)}));
    }
    const auto end = f.session.snapshot();
    for (std::size_t i = 100; i-- > 0;) {
        CHECK(f.session.undo(f.session.revision()));
        CHECK(digest(*f.session.snapshot()) == digests[i]);
    }
    CHECK(equal(*f.session.snapshot(), *start));
    for (int i = 0; i < 100; ++i) CHECK(f.session.redo(f.session.revision()));
    CHECK(equal(*f.session.snapshot(), *end) && digest(*f.session.snapshot()) == digest(*end));
}

void historyIsBounded() {
    Session session = *Session::create({25}, 48000, 3);
    const AssetId asset = *session.addAsset({Rational{0}, Rational{100}});
    const TrackId track = session.addTrack(TrackKind::Video);
    CHECK(session.apply(session.revision(), std::vector<InsertClip>{{track, {{}, {}, asset, {0, 10}, {}, Rational{1}, false}}}));
    const ClipId id = session.snapshot()->tracks[0]->clips[0].id;
    for (int i = 0; i < 5; ++i) CHECK(session.apply(session.revision(), MoveClip{id, 1}));
    for (int i = 0; i < 3; ++i) CHECK(session.undo(session.revision()));
    CHECK(session.undo(session.revision()).error() == Error::NothingToUndo);
    CHECK(session.snapshot()->tracks[0]->clips[0].frames.start == 2);
}

} // namespace

int main() {
    givesSettings();
    splitMakesIndependentHalves(false);
    splitMakesIndependentHalves(true);
    closesGaps();
    changesSpeed();
    ramps();
    holdsAPicture();
    textBelongsToOneClip();
    mediaCanMove();
    markersStay();
    canvasChanges();
    partsGoTogether();
    cutsParts();
    textsShareAStyle();
    coversHide();
    rejectionsChangeNothing();
    rollKeepsBothSidesLinked();
    volumeLines();
    slideKeepsTheRest();
    clipsChangeTracks();
    placementBelongsToOnePicture();
    pathsBelongToTheSource();
    severalSoundsGetOneVolume();
    colorsBelongToPictures();
    severalClipsMoveTogether();
    linksCanChange();
    levelsBelongToOneClip();
    crossfadeUsesWhatIsLeft();
    canvasIsChecked();
    hundredEditsUndoExactly();
    historyIsBounded();
    CHECK(Session::create({0}, 48000).error() == Error::InvalidArgument);
    // A fixed value guards the digest against accidental format changes.
    CHECK(digest(*Session::create({25}, 48000)->snapshot()) == 0xa864b9426135ed0d);
}
