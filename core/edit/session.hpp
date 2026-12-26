// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <deque>
#include <optional>
#include <variant>

#include "core/edit/model.hpp"

namespace librestory {

// Every command that names a clip applies to its whole link group, or fails
// without changing anything. PlaceClip is the exception: a placement and
// levels belong to one clip.
struct InsertClip {
    TrackId track;
    Clip clip; // the session assigns the id. A new link is taken from newLink().
};
struct RemoveClip {
    ClipId clip;
    // Closes the gap: what follows on the same tracks moves back together with its
    // linked clips, by the length of the clip or as far as there is room. Several clips
    // leave one gap for each stretch that they fill together.
    bool close = false;
    std::vector<ClipId> others = {}; // removed too, in the same edit
};
// Removes parts of a clip and of its linked clips, and closes each gap like
// RemoveClip. The parts are sorted, inside the named clip and do not overlap.
struct CutParts { ClipId clip; std::vector<Range> parts; };
// Moves back what follows an empty part of a track, like RemoveClip with close.
struct CloseGap { TrackId track; std::int64_t at = 0; }; // any frame of the gap
struct MoveClip {
    ClipId clip;
    std::int64_t delta = 0;
    TrackId track = {}; // new track of the named clip, of the same kind. Linked clips stay on theirs.
    std::vector<ClipId> others = {}; // moved too, on their tracks
};
// Links clips on different tracks, with those that are linked to them already, or
// undoes the links of all of them.
struct LinkClips { std::vector<ClipId> clips; bool linked = true; };
struct SplitClip { ClipId clip; std::int64_t at = 0; };
struct TrimHead { ClipId clip; std::int64_t delta = 0; }; // positive shortens
struct TrimTail { ClipId clip; std::int64_t delta = 0; }; // positive extends
struct RollTail { ClipId clip; std::int64_t delta = 0; }; // moves the cut after the clip
// Moves the clip between two that touch it. The one before gets longer or shorter at
// its end, and the one after at its start.
struct SlideClip { ClipId clip; std::int64_t delta = 0; };
struct SlipClip { ClipId clip; Rational delta; };         // moves the source, in seconds
// Plays the same part of the source faster, slower or backwards, so the length of
// the clip changes. Its start stays. A longer clip pushes what follows on the same
// tracks, with its linked clips, as far as needed. Linked clips keep their sync.
struct SpeedClip {
    ClipId clip;
    Rational speed{1}; // of the named clip. Linked clips change by the same factor. A ramp can only be turned around
    bool reversed = false;
    std::optional<bool> keepPitch = {}; // of the sounds, or as they are
};
// Plays the same part of the source with a speed that changes evenly from the start to the
// end. The length and what follows change as with SpeedClip. All linked clips get the same,
// so they must have the same frames, speeds and direction, else this is a BrokenLink.
struct RampClip {
    ClipId clip;
    Rational from{1}, to{1};
    std::optional<bool> keepPitch = {}; // as in SpeedClip
};
// Cuts a picture at a frame, with its linked clips, and shows the picture of that frame
// for a while in between. What follows on the same tracks moves, with its linked clips.
struct FreezeFrame { ClipId clip; std::int64_t at = 0; std::int64_t frames = 0; };
// Changes how long such a picture stands still. What follows on its track moves with it.
struct HoldClip { ClipId clip; std::int64_t frames = 0; };
struct PlaceClip {
    ClipId clip;
    Placement placement;
    std::optional<Levels> levels = {}; // unchanged if absent
    std::vector<Pose> path = {}; // replaces the old one. Its first point sets the placement
};
// Of several sounds in one edit. Everything else about them stays.
struct SetVolume { std::vector<ClipId> clips; Rational volume; };
struct SetLowCut { std::vector<ClipId> clips; std::int64_t hz = 0; }; // 0, or 10 to 500
struct SetDenoise { std::vector<ClipId> clips; std::int64_t decibels = 0; }; // 0 to 40
struct SetTone { std::vector<ClipId> clips; Tone tone; };
struct SetSpace { std::vector<ClipId> clips; Space space; };
struct SetEven { std::vector<ClipId> clips; Rational even, usual; };
struct SetUnder { std::vector<ClipId> clips; std::int64_t decibels = 0; }; // 0 to 40
// Of a clip that already shows text, and only of that one.
struct WriteText { ClipId clip; Text text; };
// Gives every other text on the track the look, the place and the path of this one. Their
// words, times and fades stay.
struct StyleTexts { ClipId like; };
// Moves or changes a clip that already is a cover.
struct CoverClip { ClipId clip; Placement placement; Cover cover; std::vector<Pose> path = {}; };
// Of a clip with a path. Without its path a clip is no longer smooth.
struct SmoothClip { ClipId clip; bool smooth = true; };
// Of pictures that come from a file.
struct SetGrade { std::vector<ClipId> clips; Grade grade; };
// Gives every other part of the same recording on the track the place, size, crop, opacity
// and path of this picture.
struct PlaceLike { ClipId like; };
// Gives clips the settings of the first one of their sort in `like`: a picture from a file,
// a text, a cover or a sound. Clips of another sort stay as they are. See styled().
struct StyleClips { std::vector<std::pair<TrackKind, Clip>> like; std::vector<ClipId> clips; };
// Of pictures that come from a file. An empty look takes it away.
struct SetLook { std::vector<ClipId> clips; Look look; };
struct SetEdge { std::vector<ClipId> clips; Edge edge; }; // pictures from a file only
// Left and right change places, also those of a crop, so that the same part stays visible.
struct MirrorClips { std::vector<ClipId> clips; bool mirrored; };
// How this picture follows the one before it. Linked clips stay as they are.
struct SetCrossing { ClipId clip; Crossing crossing; };
// Of pictures and texts.
struct SetBlend { std::vector<ClipId> clips; Blend blend; };
using Command = std::variant<std::vector<InsertClip>, RemoveClip, CutParts, CloseGap, MoveClip, LinkClips, SplitClip,
                             TrimHead, TrimTail, RollTail, SlideClip, SlipClip, SpeedClip, RampClip, FreezeFrame, HoldClip, PlaceClip, SetVolume, SetLowCut, SetDenoise, SetTone, SetSpace, SetEven, SetUnder, WriteText, StyleTexts, CoverClip, SmoothClip, SetGrade, SetLook, SetBlend, SetCrossing, MirrorClips, SetEdge, PlaceLike, StyleClips>;

// Both sides even and from 16 to 16384 pixels.
bool possibleCanvas(std::int32_t width, std::int32_t height);
// The clip with the settings that StyleClips gives it. It keeps its content, times, speed,
// fades and volume points. A movement and an even level belong to a recording, so they only
// come from a clip of the same one. From another one, the movement ends.
Clip styled(TrackKind, Clip, const std::vector<std::pair<TrackKind, Clip>>& like);
// The frame after the last one of all clips.
std::int64_t lengthOf(const Sequence&);
// The empty part of a track around a frame, if a clip follows it.
std::optional<Range> gapAt(const Track&, std::int64_t frame);

struct ClipChange {
    TrackId track;
    std::optional<Clip> before;
    std::optional<Clip> after;
};

struct ChangeSet {
    std::uint64_t revision = 0;
    std::vector<ClipChange> clips;
    std::vector<Range> dirty; // merged, sorted
};

// Owns the current revision and a bounded history. Not thread safe: one thread
// edits, any thread may read a snapshot.
class Session {
public:
    static Result<Session> create(Rational rate, std::int32_t sampleRate, std::size_t maxHistory = 1000);

    // Rebuild a stored revision. Everything is checked as if it were new input.
    static Result<Session> restore(Sequence, std::uint64_t revision, std::uint64_t nextId,
                                   std::size_t maxHistory = 1000);
    // Repeat changes made in an earlier run. They do not enter the undo history.
    Result<ChangeSet> replay(std::vector<ClipChange>, std::uint64_t nextId);

    Result<AssetId> addAsset(Asset);
    TrackId addTrack(TrackKind);
    // Not in the undo history, like addTrack().
    Result<std::uint64_t> setState(TrackId, TrackState);
    // Where the media of an asset is now. Its extent stays. Not in the undo history.
    Result<std::uint64_t> setSource(AssetId, std::string file, int stream);
    // Adds, renames or, without a name, removes. Not in the undo history either.
    Result<std::uint64_t> setMarker(std::int64_t frame, std::optional<std::string> name);
    // The size of the picture, both sides even. Clips keep their places, which are shares
    // of it. Not in the undo history either.
    Result<std::uint64_t> setCanvas(std::int32_t width, std::int32_t height);
    LinkId newLink() { return {nextId_++}; }

    Result<ChangeSet> apply(std::uint64_t base, const Command&);
    Result<ChangeSet> undo(std::uint64_t base);
    Result<ChangeSet> redo(std::uint64_t base);

    std::uint64_t revision() const { return revision_; }
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    std::uint64_t nextId() const { return nextId_; }
    std::shared_ptr<const Sequence> snapshot() const { return current_; }

private:
    using Changes = std::vector<ClipChange>;
    Session() = default;
    Result<ChangeSet> commit(Changes, std::uint64_t nextId);

    std::shared_ptr<const Sequence> current_;
    std::uint64_t revision_ = 0;
    std::uint64_t nextId_ = 1;
    std::size_t maxHistory_ = 0;
    std::deque<Changes> undo_;
    std::vector<Changes> redo_;
};

} // namespace librestory
