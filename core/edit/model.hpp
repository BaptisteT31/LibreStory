// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/time/time.hpp"

namespace librestory {

// Identities are never reused within a session. Zero means none.
template <class Tag>
struct Id {
    std::uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
    friend auto operator<=>(const Id&, const Id&) = default;
};
using AssetId = Id<struct AssetTag>;
using TrackId = Id<struct TrackTag>;
using ClipId = Id<struct ClipTag>;
using LinkId = Id<struct LinkTag>;

// Available source material in seconds, half-open. The origin may be negative.
struct Asset {
    Rational start;
    Rational end;
    std::string file = {}; // UTF-8 path with forward slashes, relative to the project if inside it
    int stream = 0;        // position in the file
    friend bool operator==(const Asset&, const Asset&) = default;
};

// Where a picture goes on the canvas. Everything is a fraction, so an edit looks
// the same at every output size.
struct Placement {
    Rational x; // centre of the picture, from the centre of the canvas, in canvas widths
    Rational y; // the same in canvas heights, positive is down
    Rational scale{1}; // 1 fits the whole picture on the canvas
    // Hidden part on each side, as a fraction of the picture. The rest stays in place.
    Rational left, top, right, bottom;
    Rational opacity{1};
    Rational turn{0}; // clockwise around the centre of the whole picture, in degrees
    friend bool operator==(const Placement&, const Placement&) = default;
};

// The volume of a sound at one moment of its file.
struct VolumePoint {
    Rational at;
    Rational volume{1};
    friend bool operator==(const VolumePoint&, const VolumePoint&) = default;
};

// How much a sound is raised in each part, in decibels from -12 to 12. See Equalizer.
struct Tone {
    std::int64_t bass = 0, clarity = 0, treble = 0;
    friend auto operator<=>(const Tone&, const Tone&) = default;
};

// Where a sound seems to be, and how much comes back from there, in percent. See Reverb.
enum class Room { Small, Hall, Echo };
struct Space {
    Room room = Room::Small; // Small without an amount
    std::int64_t amount = 0;
    friend auto operator<=>(const Space&, const Space&) = default;
};

// How loud a sound is, and how a clip appears and disappears. A picture fades
// through its opacity.
struct Levels {
    Rational volume{1};       // factor, sounds only
    std::int64_t fadeIn = 0;  // frames at the start of the clip
    std::int64_t fadeOut = 0; // frames at its end. Both together fit into the clip
    // Frames at the start during which the clip before it on the track goes on and
    // gives way to this one. Not together with fadeIn. See crossfade().
    std::int64_t crossfade = 0;
    // Sounds only. -1 leaves the left channel alone, 1 the right one, 0 changes nothing.
    Rational balance{0};
    // Sounds only. Removes what lies below this frequency in the file, in hertz. 0 is off.
    std::int64_t lowCut = 0;
    // Sounds only. How far quiet and loud parts are brought to the usual loudness of the
    // recording, from 0 to 1, and that loudness in LUFS. It is 0 without this effect.
    Rational even{0}, usual{0};
    // Sounds only. How many decibels lower it plays while a sound without this is heard.
    std::int64_t under = 0;
    bool keepPitch = false; // sounds only, at another speed
    // Sounds only, sorted. Another factor, which changes evenly between two points and
    // stands still outside them.
    std::vector<VolumePoint> line = {};
    // Sounds only. By how many decibels a noise that is always there gets lower.
    std::int64_t denoise = 0;
    Tone tone = {}; // sounds only
    Space space = {}; // sounds only
    friend bool operator==(const Levels&, const Levels&) = default;
};

// Words that a clip shows instead of a file, centred on the canvas.
struct Text {
    std::string content = {}; // UTF-8. Empty for a clip that shows its file
    Rational size{Rational(2, 25)}; // of the letters, in canvas heights
    std::uint32_t color = 0xffffff; // red, green and blue, 8 bits each
    bool box = false;               // a dark area behind the words
    std::string font = {};          // the family. Empty for the usual one
    bool bold = false;
    Rational outline{};             // how far it goes around the letters, in sizes of the letters
    std::uint32_t outlineColor = 0;
    friend bool operator==(const Text&, const Text&) = default;
};

// A rectangle that hides what lies below it, instead of a picture. Its placement has
// no scale and no crop.
struct Cover {
    Rational width, height; // of the canvas. Zero for a clip that is no cover
    Rational blur; // how far colors spread, in canvas heights. Zero is plain black
    explicit operator bool() const { return width != Rational{0}; }
    friend bool operator==(const Cover&, const Cover&) = default;
};

// A point of a curve: what is as light as "from" becomes as light as "to". Both from 0 to 1.
struct CurvePoint {
    Rational from, to;
    friend bool operator==(const CurvePoint&, const CurvePoint&) = default;
};
inline constexpr std::size_t mostCurvePoints = 16;

// Other colors, each from -1 to 1. Zero changes nothing. graded() explains them.
struct Grade {
    Rational brightness, contrast, saturation, warmth;
    // From 0 to 1, how much of a green or blue screen behind the picture becomes transparent.
    Rational noGreen = {}, noBlue = {};
    Rational shadows = {}, highlights = {}; // from -1 to 1, the dark and the light parts alone
    // For all colors together, red, green and blue. Each has 2 or more points, sorted by
    // "from" and never two at one place, or none and changes nothing.
    std::array<std::vector<CurvePoint>, 4> curves = {};
    friend bool operator==(const Grade&, const Grade&) = default;
};

// Colors from a table that another program made, after those of the grade.
struct Look {
    std::string file = {}; // UTF-8, the name of a file in the folder "looks" of the project. Empty for none
    Rational strength = {}; // above 0 and up to 1. 0 only without a file
    friend bool operator==(const Look&, const Look&) = default;
};

// The edge of what a crop leaves of a picture.
struct Edge {
    Rational round{0};  // radius of the corners, as a share of half the shorter side. 1 makes a circle of a square
    Rational border{0}; // width of a line inside the edge, as a share of the height of the canvas
    std::uint32_t color = 0xffffff; // of the line, 0xRRGGBB
    // What can be seen of it.
    explicit operator bool() const { return round != Rational{0} || border != Rational{0}; }
    friend bool operator==(const Edge&, const Edge&) = default;
};

// How a picture meets what lies below it. The names are those of other editors, and
// blended() in compose.cpp defines them. What is below everything is black.
enum class Blend { Normal, Screen, Add, Multiply, Overlay };

// How a clip takes the place of the one before it during levels.crossfade. A wipe uncovers
// it in that direction, and a push moves both of them that way. Sounds always mix.
enum class Crossing { Mix, WipeRight, WipeLeft, WipeDown, WipeUp, PushRight, PushLeft, PushDown, PushUp };

// One point of a movement. It belongs to a moment of the source, so it stays with what
// the picture shows when the clip is cut, trimmed, reversed or played faster.
struct Pose {
    Rational at;
    Placement placement = {};
    Rational width = {}, height = {}; // of a cover, otherwise zero
    friend bool operator==(const Pose&, const Pose&) = default;
};

struct Clip {
    ClipId id;
    LinkId link;
    AssetId asset;
    Range frames;      // position in the sequence
    Rational sourceIn; // lowest source time used, also for a reversed clip
    Rational speed{1}; // source seconds per sequence second, always positive. See `ramp`
    bool reversed = false;
    Placement placement = {}; // pictures only
    Levels levels = {};
    Text text = {}; // pictures only. The asset of such a clip only limits its length
    Cover cover = {}; // the same. Not together with text
    // Sorted. Between two points every value changes evenly, and outside them it stands
    // still. The placement and the size of a cover are those of the first point.
    std::vector<Pose> path = {};
    // Starts and stops gently at every point instead of changing evenly. Only with a path.
    bool smooth = false;
    Grade grade = {}; // pictures from a file only
    Blend blend = Blend::Normal; // pictures and texts, not covers
    Look look = {}; // pictures from a file only
    // What each frame adds to the speed, which is the one at the start. So the speed changes
    // evenly, and both parts of a cut clip go on as before. Also below zero.
    Rational ramp{0};
    Crossing crossing = Crossing::Mix; // pictures, texts and covers. Only seen with a crossfade
    bool mirrored = false; // pictures from a file only: left and right change places
    Edge edge = {}; // the same
    friend bool operator==(const Clip&, const Clip&) = default;
};

enum class TrackKind { Video, Audio };

struct TrackState {
    bool locked = false; // its clips cannot be changed
    bool muted = false;  // not heard or seen
    bool solo = false;   // the tracks of its kind without this are not heard or seen
    friend bool operator==(const TrackState&, const TrackState&) = default;
};

struct Track {
    TrackId id;
    TrackKind kind = TrackKind::Video;
    TrackState state = {};
    std::vector<Clip> clips; // sorted, never overlapping
    friend bool operator==(const Track&, const Track&) = default;
};

// One immutable revision. Unchanged tracks are shared between revisions.
struct Sequence {
    Rational rate{25};
    std::int32_t sampleRate = 48000;
    std::int32_t width = 1920; // canvas, both sides even because video formats need it
    std::int32_t height = 1080;
    std::map<AssetId, Asset> assets;
    std::vector<std::shared_ptr<const Track>> tracks; // bottom to top
    std::map<std::int64_t, std::string> markers = {}; // names by frame, which may be empty
};

// Whether a track is heard or seen. A muted track is not, even with solo.
bool active(const Sequence&, const Track&);
// Source time from `sourceIn` to where a clip is after a number of frames, counted in the
// direction of the file. Below zero if they are.
Rational sourceSpan(const Sequence&, const Clip&, std::int64_t frames);
// The speed after the last frame.
Rational endSpeed(const Clip&);
// Where a clip is in its file at a moment in frames after its start, in seconds.
double sourceAt(const Sequence&, const Clip&, double moment);
// How many frames longer a clip can get at its start or its end with this much more of its
// source. With a ramp, not further than to a tenth or ten times the usual speed.
std::int64_t longer(const Sequence&, const Clip&, bool end, const Rational& seconds);
// The moment of the source whose picture a clip shows at a frame of the sequence.
Rational pictureTime(const Sequence&, const Clip&, std::int64_t frame);
// A picture that stands still is a clip that is so slow that an hour of it covers 3.6 ms
// of its file. Everything else about it works as for other clips.
bool held(const Clip&);
// Frames of levels.crossfade that can be shown. The clip before must end where this
// one starts, without a fade, and its source must go on after its end. Otherwise
// this is 0 and the cut is a plain one. The wish stays in the project, so moving a
// clip away and back changes nothing. May throw std::overflow_error.
std::int64_t crossfade(const Sequence&, const Clip* before, const Clip&);
// Share of a clip that is visible or audible, from 0 to 1, at a moment in frames
// after its start.
double faded(const Clip&, double moment);
// The clip as it looks at a frame of the sequence, without a path.
Clip posed(const Sequence&, const Clip&, std::int64_t frame);
// The path of a clip after the look of a frame has become a point of it.
std::vector<Pose> withPose(const Sequence&, const Clip&, std::int64_t frame, const Placement&, const Cover&);
// The path without the point of a frame, if there is one.
std::vector<Pose> withoutPose(const Sequence&, const Clip&, std::int64_t frame);
// The frame of the sequence that shows a point. It can lie outside the clip.
std::int64_t frameOf(const Sequence&, const Clip&, const Rational& at);
// The same for the line of a sound.
std::vector<VolumePoint> withVolume(const Sequence&, const Clip&, std::int64_t frame, const Rational& volume);
std::vector<VolumePoint> withoutVolume(const Sequence&, const Clip&, std::int64_t frame);
// The points of a line by seconds of the file, and the factor at one of them, see sourceAt().
std::vector<std::pair<double, double>> volumeLine(const Clip&);
double along(const std::vector<std::pair<double, double>>& line, double seconds);
bool equal(const Sequence&, const Sequence&);
// Stable across runs and platforms. Covers everything that defines the edit.
std::uint64_t digest(const Sequence&);

} // namespace librestory
