// SPDX-License-Identifier: GPL-3.0-only
#include "core/edit/session.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace librestory {
namespace {

double real(const Rational& value) { return static_cast<double>(value.num()) / static_cast<double>(value.den()); }

constexpr std::size_t longestName = 1000; // of a marker, in bytes
constexpr std::size_t longestPath = 10'000; // points

// Thrown inside the core only. Session::apply converts it to a Result.
struct Rejected { Error error; };

struct Member {
    TrackId track;
    const Clip* clip;
};

// ponytail: linear lookup, about 10 us for 10,000 clips. Add an index when profiles ask for it.
std::vector<Member> group(const Sequence& sequence, ClipId id) {
    std::vector<Member> members;
    for (const auto& track : sequence.tracks)
        for (const auto& clip : track->clips)
            if (clip.id == id) members.push_back({track->id, &clip});
    if (members.empty()) throw Rejected{Error::UnknownClip};
    const LinkId link = members.front().clip->link;
    if (!link) return members;
    members.clear();
    for (const auto& track : sequence.tracks)
        for (const auto& clip : track->clips)
            if (clip.link == link) members.push_back({track->id, &clip});
    return members;
}

// Several clips and all that is linked to them, each once.
std::vector<Member> group(const Sequence& sequence, const std::vector<ClipId>& wanted) {
    if (wanted.size() == 1) return group(sequence, wanted.front());
    std::set<std::uint64_t> ids, links;
    for (const ClipId id : wanted) ids.insert(id.value);
    std::size_t found = 0;
    for (const auto& track : sequence.tracks)
        for (const auto& clip : track->clips)
            if (ids.contains(clip.id.value)) {
                ++found;
                if (clip.link) links.insert(clip.link.value);
            }
    if (found == 0 || found != ids.size()) throw Rejected{Error::UnknownClip};
    std::vector<Member> members;
    for (const auto& track : sequence.tracks)
        for (const auto& clip : track->clips)
            if (ids.contains(clip.id.value) || (clip.link && links.contains(clip.link.value))) members.push_back({track->id, &clip});
    return members;
}

std::vector<ClipId> with(ClipId first, std::vector<ClipId> others) {
    others.insert(others.begin(), first);
    return others;
}

// A shorter clip keeps as much of its fades as fits.
Clip fitted(Clip clip) {
    const std::int64_t length = std::max<std::int64_t>(0, clip.frames.end - clip.frames.start);
    clip.levels.fadeIn = std::min(clip.levels.fadeIn, length);
    clip.levels.crossfade = std::min(clip.levels.crossfade, length);
    clip.levels.fadeOut = std::min(clip.levels.fadeOut, length - std::max(clip.levels.fadeIn, clip.levels.crossfade));
    return clip;
}

Clip trimmedHead(const Sequence& sequence, Clip clip, std::int64_t delta) {
    if (!clip.reversed) clip.sourceIn = clip.sourceIn + sourceSpan(sequence, clip, delta);
    clip.speed = clip.speed + clip.ramp * Rational{delta};
    clip.frames.start = checkedAdd(clip.frames.start, delta);
    return fitted(clip);
}

Clip trimmedTail(const Sequence& sequence, Clip clip, std::int64_t delta) {
    if (clip.reversed) clip.sourceIn = clip.sourceIn + sourceSpan(sequence, clip, checkedSub(0, delta));
    clip.frames.end = checkedAdd(clip.frames.end, delta);
    return fitted(clip);
}

// The first point of a path decides what the clip itself says.
void follow(Clip& clip, const std::vector<Pose>& path) {
    clip.path = path;
    clip.smooth = clip.smooth && !path.empty();
    if (path.empty()) return;
    clip.placement = path.front().placement;
    if (clip.cover) {
        clip.cover.width = path.front().width;
        clip.cover.height = path.front().height;
    }
}

const Rational heldSpeed{1, 1'000'000};

struct Builder {
    const Sequence& sequence;
    std::uint64_t& nextId;
    std::vector<ClipChange> changes;

    using Shifts = std::map<std::uint64_t, std::int64_t>; // by clip

    void change(const Member& member, std::optional<Clip> after) {
        changes.push_back({member.track, *member.clip, std::move(after)});
    }

    void operator()(const std::vector<InsertClip>& inserts) {
        if (inserts.empty()) throw Rejected{Error::InvalidArgument};
        for (auto [track, clip] : inserts) {
            if (clip.link.value >= nextId) throw Rejected{Error::InvalidArgument};
            clip.id = {nextId++};
            changes.push_back({track, std::nullopt, clip});
        }
    }

    void operator()(const RemoveClip& command) {
        const auto named = with(command.clip, command.others);
        const auto members = group(sequence, named);
        for (const auto& member : members) change(member, std::nullopt);
        if (!command.close) return;
        std::set<std::uint64_t> gone;
        std::vector<Range> parts;
        for (const auto& member : members) {
            gone.insert(member.clip->id.value);
            if (std::ranges::find(named, member.clip->id) != named.end()) parts.push_back(member.clip->frames);
        }
        std::ranges::sort(parts, {}, &Range::start);
        std::vector<Range> joined;
        for (const Range& part : parts) {
            if (joined.empty() || part.start > joined.back().end) joined.push_back(part);
            else joined.back().end = std::max(joined.back().end, part.end);
        }
        // From the last one, so that the earlier ones find everything in its place.
        Shifts shifts;
        for (std::size_t i = joined.size(); i-- > 0;) {
            std::set<std::uint64_t> follow;
            for (const auto& member : members) {
                std::size_t own = 0; // a linked clip can lie beside the part
                while (own + 1 < joined.size() && member.clip->frames.end > joined[own + 1].start) ++own;
                if (own != i) continue;
                for (const auto& clip : track(member.track).clips)
                    if (clip.frames.start >= member.clip->frames.end) follow.insert(clip.id.value);
            }
            moveBack(follow, gone, joined[i].end - joined[i].start, shifts);
        }
        shift(shifts);
    }

    void operator()(const LinkClips& command) {
        const auto members = group(sequence, command.clips);
        std::set<std::uint64_t> links, tracks;
        for (const auto& member : members) {
            links.insert(member.clip->link.value);
            tracks.insert(member.track.value);
        }
        const bool none = links.size() == 1 && links.contains(0), one = links.size() == 1 && !none;
        if (command.linked ? one || members.size() < 2 || tracks.size() < members.size() : none) throw Rejected{Error::InvalidArgument};
        const LinkId link = command.linked ? LinkId{nextId++} : LinkId{};
        for (const auto& member : members) {
            Clip clip = *member.clip;
            clip.link = link;
            if (clip != *member.clip) change(member, clip);
        }
    }

    void operator()(const CutParts& command) {
        const auto members = group(sequence, command.clip);
        const Range named = std::find_if(members.begin(), members.end(), [&](const Member& m) { return m.clip->id == command.clip; })->clip->frames;
        // What stays between the parts. Linked clips can reach further at both ends.
        std::vector<Range> kept{{std::numeric_limits<std::int64_t>::min(), 0}};
        std::int64_t before = named.start, length = 0;
        for (const Range& part : command.parts) {
            if (part.start < before || part.end <= part.start || part.end > named.end) throw Rejected{Error::InvalidArgument};
            kept.back().end = before = part.start;
            kept.push_back({part.end, 0});
            before = part.end;
            length += part.end - part.start;
        }
        if (command.parts.empty()) throw Rejected{Error::InvalidArgument};
        kept.back().end = std::numeric_limits<std::int64_t>::max();
        // As after a split, each stretch is a group of its own.
        std::vector<LinkId> links{members.front().clip->link};
        while (links.size() < kept.size()) links.push_back(links.front() ? LinkId{nextId++} : LinkId{});

        std::set<std::uint64_t> own, follow;
        for (const auto& member : members) own.insert(member.clip->id.value);
        std::int64_t room = length;
        for (const auto& member : members) {
            const Clip& clip = *member.clip;
            std::int64_t gone = 0, end = clip.frames.start;
            bool first = true;
            for (std::size_t i = 0; i < kept.size(); ++i) {
                if (i) gone += kept[i].start - kept[i - 1].end;
                const Range frames{std::max(clip.frames.start, kept[i].start), std::min(clip.frames.end, kept[i].end)};
                if (frames.start >= frames.end) continue;
                Clip piece = clip; // without a fade at a cut
                if (frames.start > clip.frames.start) piece.levels.fadeIn = piece.levels.crossfade = 0;
                if (frames.end < clip.frames.end) piece.levels.fadeOut = 0;
                piece = trimmedHead(sequence, piece, frames.start - clip.frames.start);
                piece = trimmedTail(sequence, piece, frames.end - clip.frames.end);
                piece.frames = {frames.start - gone, frames.end - gone};
                piece.link = links[i];
                end = piece.frames.end;
                if (first) {
                    change(member, piece);
                } else {
                    piece.id = {nextId++};
                    changes.push_back({member.track, std::nullopt, piece});
                }
                first = false;
            }
            if (first) change(member, std::nullopt);
            for (const auto& other : track(member.track).clips)
                if (other.frames.start >= clip.frames.end && !own.contains(other.id.value)) {
                    follow.insert(other.id.value);
                    if (!first) room = std::min(room, other.frames.start - end);
                }
        }
        moveBack(follow, own, room);
    }

    void operator()(const CloseGap& command) {
        const Track& edited = track(command.track);
        const auto gap = gapAt(edited, command.at);
        if (!gap) throw Rejected{Error::NoEditPoint};
        std::set<std::uint64_t> follow;
        for (const auto& clip : edited.clips)
            if (clip.frames.start >= gap->end) follow.insert(clip.id.value);
        if (moveBack(follow, {}, gap->end - gap->start) == 0) throw Rejected{Error::Overlap};
    }

    // Moves clips and all that is linked to them, by the wanted length or as far as
    // there is room. Returns the distance.
    std::int64_t moveBack(const std::set<std::uint64_t>& follow, const std::set<std::uint64_t>& gone, std::int64_t room) {
        Shifts shifts;
        room = moveBack(follow, gone, room, shifts);
        shift(shifts);
        return room;
    }

    // The same after earlier moves, which are not changes yet.
    std::int64_t moveBack(const std::set<std::uint64_t>& follow, const std::set<std::uint64_t>& gone, std::int64_t room, Shifts& shifts) {
        const auto moved = [&](const Clip& clip) {
            const auto found = shifts.find(clip.id.value);
            return found == shifts.end() ? 0 : found->second;
        };
        const auto ids = withLinks(follow, gone);
        const auto moves = [&](const Clip& clip) { return ids.contains(clip.id.value); };
        // A clip that stays stops the ones after it, and so does the start.
        for (const auto& shared : sequence.tracks) {
            std::optional<std::int64_t> end = 0; // of the clip before, if that one stays
            for (const auto& clip : shared->clips) {
                if (gone.contains(clip.id.value)) continue;
                const bool moving = moves(clip);
                if (moving && end) room = std::min(room, clip.frames.start + moved(clip) - *end);
                end = moving ? std::nullopt : std::optional{clip.frames.end + moved(clip)};
            }
        }
        for (const auto id : ids) shifts[id] -= room;
        return room;
    }

    // The clips to follow and all that is linked to them, without those that are gone.
    std::set<std::uint64_t> withLinks(const std::set<std::uint64_t>& follow, const std::set<std::uint64_t>& gone) const {
        std::set<std::uint64_t> links, ids;
        for (const auto& shared : sequence.tracks)
            for (const auto& clip : shared->clips)
                if (clip.link && !gone.contains(clip.id.value) && follow.contains(clip.id.value)) links.insert(clip.link.value);
        for (const auto& shared : sequence.tracks)
            for (const auto& clip : shared->clips)
                if (!gone.contains(clip.id.value) && (follow.contains(clip.id.value) || (clip.link && links.contains(clip.link.value))))
                    ids.insert(clip.id.value);
        return ids;
    }

    void shift(const Shifts& shifts) {
        for (const auto& shared : sequence.tracks)
            for (const auto& clip : shared->clips)
                if (const auto found = shifts.find(clip.id.value); found != shifts.end() && found->second) {
                    Clip moved = clip;
                    moved.frames = {checkedAdd(clip.frames.start, found->second), checkedAdd(clip.frames.end, found->second)};
                    change({shared->id, &clip}, moved);
                }
    }

    void shift(const std::set<std::uint64_t>& ids, std::int64_t delta) {
        Shifts shifts;
        for (const auto id : ids) shifts[id] = delta;
        shift(shifts);
    }

    void operator()(const MoveClip& command) {
        for (const auto& member : group(sequence, with(command.clip, command.others))) {
            Clip clip = *member.clip;
            clip.frames = {checkedAdd(clip.frames.start, command.delta),
                           checkedAdd(clip.frames.end, command.delta)};
            if (command.track && clip.id == command.clip && command.track != member.track) {
                if (track(command.track).kind != track(member.track).kind) throw Rejected{Error::InvalidArgument};
                change(member, std::nullopt);
                changes.push_back({command.track, std::nullopt, clip});
            } else {
                change(member, clip);
            }
        }
    }

    void operator()(const SplitClip& command) {
        const auto members = group(sequence, command.clip);
        const auto inside = [&](const Clip& clip) {
            return command.at > clip.frames.start && command.at < clip.frames.end;
        };
        for (const auto& member : members)
            if (member.clip->id == command.clip && !inside(*member.clip))
                throw Rejected{Error::NoEditPoint};
        // Each side becomes its own group, so either half can be edited alone.
        const LinkId right = members.front().clip->link ? LinkId{nextId++} : LinkId{};
        for (const auto& member : members) {
            const Clip& clip = *member.clip;
            if (inside(clip)) {
                // No fade at the cut, so that it stays invisible.
                Clip head = clip, tail = clip;
                head.levels.fadeOut = tail.levels.fadeIn = tail.levels.crossfade = 0;
                tail.crossing = Crossing::Mix;
                change(member, trimmedTail(sequence, head, command.at - clip.frames.end));
                tail = trimmedHead(sequence, tail, command.at - clip.frames.start);
                tail.id = {nextId++};
                tail.link = right;
                changes.push_back({member.track, std::nullopt, tail});
            } else if (clip.frames.start >= command.at) {
                Clip moved = clip;
                moved.link = right;
                change(member, moved);
            }
        }
    }

    void operator()(const TrimHead& command) {
        for (const auto& member : group(sequence, command.clip))
            change(member, trimmedHead(sequence, *member.clip, command.delta));
    }

    void operator()(const TrimTail& command) {
        for (const auto& member : group(sequence, command.clip))
            change(member, trimmedTail(sequence, *member.clip, command.delta));
    }

    void operator()(const RollTail& command) {
        std::vector<ClipId> rolled;
        std::vector<ClipId> required;
        for (const auto& member : group(sequence, command.clip)) {
            const auto& clips = track(member.track).clips;
            const auto next = std::next(std::find(clips.begin(), clips.end(), *member.clip));
            if (next == clips.end() || next->frames.start != member.clip->frames.end)
                throw Rejected{Error::NoEditPoint};
            if (next->link && next->link == member.clip->link) throw Rejected{Error::BrokenLink};
            change(member, trimmedTail(sequence, *member.clip, command.delta));
            change({member.track, &*next}, trimmedHead(sequence, *next, command.delta));
            rolled.push_back(next->id);
            for (const auto& linked : group(sequence, next->id)) required.push_back(linked.clip->id);
        }
        // Rolling only part of the following group would lose its synchronization.
        for (const ClipId id : required)
            if (std::find(rolled.begin(), rolled.end(), id) == rolled.end())
                throw Rejected{Error::BrokenLink};
    }

    void operator()(const SlideClip& command) {
        std::set<ClipId> moved;
        std::vector<ClipId> required;
        for (const auto& member : group(sequence, command.clip)) {
            const auto& clips = track(member.track).clips;
            const auto self = std::find(clips.begin(), clips.end(), *member.clip), next = std::next(self);
            if (self == clips.begin() || next == clips.end() || std::prev(self)->frames.end != self->frames.start || next->frames.start != self->frames.end)
                throw Rejected{Error::NoEditPoint};
            const auto before = std::prev(self);
            Clip clip = *self;
            clip.frames = {checkedAdd(clip.frames.start, command.delta), checkedAdd(clip.frames.end, command.delta)};
            change({member.track, &*before}, trimmedTail(sequence, *before, command.delta));
            change(member, clip);
            change({member.track, &*next}, trimmedHead(sequence, *next, command.delta));
            for (const auto& neighbor : {before, next}) {
                if (neighbor->link && neighbor->link == self->link) throw Rejected{Error::BrokenLink};
                moved.insert(neighbor->id);
                for (const auto& linked : group(sequence, neighbor->id)) required.push_back(linked.clip->id);
            }
        }
        // What is linked to a neighbor has to change with it.
        for (const ClipId id : required)
            if (!moved.contains(id)) throw Rejected{Error::BrokenLink};
    }

    void operator()(const SlipClip& command) {
        for (const auto& member : group(sequence, command.clip)) {
            Clip clip = *member.clip;
            clip.sourceIn = clip.sourceIn + command.delta;
            change(member, clip);
        }
    }

    void operator()(const SpeedClip& command) {
        if (command.speed <= Rational{0}) throw Rejected{Error::InvalidArgument};
        const auto members = group(sequence, command.clip);
        const Clip& named = *std::find_if(members.begin(), members.end(), [&](const Member& m) { return m.clip->id == command.clip; })->clip;
        const Rational factor = command.speed / named.speed, origin{named.frames.start};
        const bool turn = command.reversed != named.reversed;
        std::set<std::uint64_t> own, follow;
        for (const auto& member : members) own.insert(member.clip->id.value);
        std::int64_t push = 0;
        for (const auto& member : members) {
            Clip clip = *member.clip;
            if (clip.ramp != Rational{0} && factor != Rational{1}) throw Rejected{Error::InvalidArgument};
            if (turn) { // mirrored inside the named clip, which keeps the group in sync
                clip.reversed = !clip.reversed;
                clip.speed = endSpeed(clip);
                clip.ramp = Rational{0} - clip.ramp;
                clip.frames = {checkedSub(checkedAdd(named.frames.start, named.frames.end), member.clip->frames.end),
                               checkedSub(checkedAdd(named.frames.start, named.frames.end), member.clip->frames.start)};
            }
            // Whole frames inside the exact new range, so the source never runs out.
            const Rational start = origin + (Rational{clip.frames.start} - origin) / factor;
            const Rational end = origin + (Rational{clip.frames.end} - origin) / factor;
            clip.speed = clip.speed * factor;
            if (command.keepPitch && track(member.track).kind == TrackKind::Audio) clip.levels.keepPitch = *command.keepPitch;
            clip.frames = {-floor(Rational{0} - start), floor(end)};
            const Rational lost = clip.reversed ? end - Rational{clip.frames.end} : Rational{clip.frames.start} - start;
            clip.sourceIn = clip.sourceIn + lost / sequence.rate * clip.speed;
            change(member, fitted(clip));
            for (const auto& other : track(member.track).clips)
                if (other.frames.start >= member.clip->frames.end && !own.contains(other.id.value)) {
                    follow.insert(other.id.value);
                    push = std::max(push, checkedSub(clip.frames.end, other.frames.start));
                }
        }
        shift(withLinks(follow, own), push);
    }

    void operator()(const RampClip& command) {
        if (command.from <= Rational{0} || command.to <= Rational{0}) throw Rejected{Error::InvalidArgument};
        const auto members = group(sequence, command.clip);
        const Clip named = *std::find_if(members.begin(), members.end(), [&](const Member& m) { return m.clip->id == command.clip; })->clip;
        if (held(named)) throw Rejected{Error::InvalidArgument};
        const Rational whole = sourceSpan(sequence, named, named.frames.end - named.frames.start);
        // Whole frames, so the source never runs out.
        const std::int64_t length = floor(whole * sequence.rate * Rational{2} / (command.from + command.to));
        if (length < 1) throw Rejected{Error::EmptyClip};
        std::set<std::uint64_t> own, follow;
        for (const auto& member : members) own.insert(member.clip->id.value);
        std::int64_t push = 0;
        for (const auto& member : members) {
            Clip clip = *member.clip;
            if (clip.frames != named.frames || clip.speed != named.speed || clip.ramp != named.ramp || clip.reversed != named.reversed) throw Rejected{Error::BrokenLink};
            clip.speed = command.from;
            clip.ramp = (command.to - command.from) / Rational{length};
            clip.frames.end = checkedAdd(clip.frames.start, length);
            if (command.keepPitch && track(member.track).kind == TrackKind::Audio) clip.levels.keepPitch = *command.keepPitch;
            if (clip.reversed) clip.sourceIn = clip.sourceIn + whole - sourceSpan(sequence, clip, length);
            // Part of an earlier ramp can begin at a very long fraction. Another one on top of
            // it would not fit any more, so a moment that nobody can notice is left out.
            constexpr std::int64_t fine = 1'000'000;
            if (clip.sourceIn.den() > fine) clip.sourceIn = std::max(sequence.assets.at(clip.asset).start, Rational(floor(clip.sourceIn * Rational{fine}), fine));
            change(member, fitted(clip));
            for (const auto& other : track(member.track).clips)
                if (other.frames.start >= member.clip->frames.end && !own.contains(other.id.value)) {
                    follow.insert(other.id.value);
                    push = std::max(push, checkedSub(clip.frames.end, other.frames.start));
                }
        }
        shift(withLinks(follow, own), push);
    }

    void operator()(const FreezeFrame& command) {
        if (command.frames <= 0) throw Rejected{Error::InvalidArgument};
        const auto members = group(sequence, command.clip);
        std::vector<ClipChange> stills;
        for (const auto& member : members) {
            const Clip& clip = *member.clip;
            if (track(member.track).kind != TrackKind::Video || command.at <= clip.frames.start || command.at >= clip.frames.end) continue;
            Clip still = posed(sequence, clip, command.at);
            still.link = {};
            still.levels = {};
            still.sourceIn = pictureTime(sequence, clip, command.at);
            still.speed = heldSpeed;
            still.ramp = Rational{0};
            still.reversed = false;
            still.frames = {command.at, checkedAdd(command.at, command.frames)};
            stills.push_back({member.track, std::nullopt, still});
        }
        if (stills.empty()) throw Rejected{Error::NoEditPoint};
        (*this)(SplitClip{command.clip, command.at});
        std::set<std::uint64_t> own, follow;
        for (const auto& member : members) {
            own.insert(member.clip->id.value);
            for (const auto& other : track(member.track).clips)
                if (other.frames.start >= command.at) follow.insert(other.id.value);
        }
        for (auto& made : changes)
            if (made.after && made.after->frames.start >= command.at)
                made.after->frames = {checkedAdd(made.after->frames.start, command.frames), checkedAdd(made.after->frames.end, command.frames)};
        for (auto& still : stills) {
            still.after->id = {nextId++};
            changes.push_back(still);
        }
        shift(withLinks(follow, own), command.frames);
    }

    void operator()(const HoldClip& command) {
        const auto members = group(sequence, command.clip);
        if (command.frames <= 0) throw Rejected{Error::InvalidArgument};
        std::set<std::uint64_t> own, follow;
        std::int64_t more = 0;
        for (const auto& member : members) {
            if (!held(*member.clip)) throw Rejected{Error::InvalidArgument};
            own.insert(member.clip->id.value);
            if (member.clip->id == command.clip) more = checkedSub(command.frames, member.clip->frames.end - member.clip->frames.start);
        }
        for (const auto& member : members) {
            change(member, trimmedTail(sequence, *member.clip, more));
            for (const auto& other : track(member.track).clips)
                if (other.frames.start >= member.clip->frames.end) follow.insert(other.id.value);
        }
        shift(withLinks(follow, own), more);
    }

    void operator()(const PlaceClip& command) {
        for (const auto& member : group(sequence, command.clip)) {
            if (member.clip->id != command.clip) continue;
            Clip clip = *member.clip;
            clip.placement = command.placement;
            if (command.levels) clip.levels = *command.levels;
            follow(clip, command.path);
            change(member, clip);
        }
    }

    void operator()(const SetVolume& command) {
        each(command.clips, [&](Clip& clip) { clip.levels.volume = command.volume; });
    }

    void operator()(const SetLowCut& command) {
        each(command.clips, [&](Clip& clip) { clip.levels.lowCut = command.hz; });
    }

    void operator()(const SetTone& command) {
        each(command.clips, [&](Clip& clip) { clip.levels.tone = command.tone; });
    }

    void operator()(const SetSpace& command) {
        each(command.clips, [&](Clip& clip) { clip.levels.space = command.space; });
    }

    void operator()(const SetDenoise& command) {
        each(command.clips, [&](Clip& clip) { clip.levels.denoise = command.decibels; });
    }

    void operator()(const SetUnder& command) {
        each(command.clips, [&](Clip& clip) { clip.levels.under = command.decibels; });
    }

    void operator()(const SetEven& command) {
        each(command.clips, [&](Clip& clip) {
            clip.levels.even = command.even;
            clip.levels.usual = command.usual;
        });
    }

    // Changes several clips in the same way.
    template <class Set>
    void each(const std::vector<ClipId>& clips, const Set& set) {
        std::set<ClipId> wanted(clips.begin(), clips.end());
        if (wanted.empty()) throw Rejected{Error::InvalidArgument};
        for (const auto& track : sequence.tracks)
            for (const auto& found : track->clips) {
                if (!wanted.erase(found.id)) continue;
                Clip clip = found;
                set(clip);
                if (clip != found) change({track->id, &found}, clip);
            }
        if (!wanted.empty()) throw Rejected{Error::UnknownClip};
        if (changes.empty()) throw Rejected{Error::InvalidArgument}; // they already have it
    }

    void operator()(const WriteText& command) {
        for (const auto& member : group(sequence, command.clip)) {
            if (member.clip->id != command.clip) continue;
            Clip clip = *member.clip;
            if (clip.text.content.empty() || command.text.content.empty()) throw Rejected{Error::InvalidArgument};
            clip.text = command.text;
            change(member, clip);
        }
    }

    void operator()(const StyleTexts& command) {
        for (const auto& track : sequence.tracks) {
            const auto like = std::find_if(track->clips.begin(), track->clips.end(), [&](const Clip& c) { return c.id == command.like; });
            if (like == track->clips.end()) continue;
            if (like->text.content.empty()) throw Rejected{Error::InvalidArgument};
            for (const auto& other : track->clips) {
                if (other.text.content.empty()) continue;
                Clip clip = other;
                clip.text = like->text;
                clip.text.content = other.text.content;
                clip.placement = like->placement;
                clip.path = like->path;
                clip.smooth = like->smooth;
                clip.blend = like->blend;
                if (clip != other) change({track->id, &other}, clip);
            }
            if (changes.empty()) throw Rejected{Error::InvalidArgument}; // they already look the same
            return;
        }
        throw Rejected{Error::UnknownClip};
    }

    void operator()(const PlaceLike& command) {
        for (const auto& track : sequence.tracks) {
            const auto like = std::find_if(track->clips.begin(), track->clips.end(), [&](const Clip& c) { return c.id == command.like; });
            if (like == track->clips.end()) continue;
            if (track->kind != TrackKind::Video || !like->text.content.empty() || like->cover) throw Rejected{Error::InvalidArgument};
            for (const auto& other : track->clips) {
                if (other.asset != like->asset || !other.text.content.empty() || other.cover) continue;
                Clip clip = other;
                clip.placement = like->placement;
                clip.path = like->path;
                clip.smooth = like->smooth;
                if (clip != other) change({track->id, &other}, clip);
            }
            if (changes.empty()) throw Rejected{Error::InvalidArgument}; // they already are there
            return;
        }
        throw Rejected{Error::UnknownClip};
    }

    void operator()(const SetGrade& command) {
        each(command.clips, [&](Clip& clip) { clip.grade = command.grade; });
    }

    void operator()(const SetEdge& command) {
        each(command.clips, [&](Clip& clip) { clip.edge = command.edge; });
    }

    void operator()(const SetLook& command) {
        each(command.clips, [&](Clip& clip) { clip.look = command.look; });
    }

    void operator()(const StyleClips& command) {
        const std::set<ClipId> pictures = [&] {
            std::set<ClipId> ids;
            for (const auto& track : sequence.tracks)
                if (track->kind == TrackKind::Video)
                    for (const Clip& clip : track->clips) ids.insert(clip.id);
            return ids;
        }();
        each(command.clips, [&](Clip& clip) { clip = styled(pictures.contains(clip.id) ? TrackKind::Video : TrackKind::Audio, clip, command.like); });
    }

    void operator()(const MirrorClips& command) {
        each(command.clips, [&](Clip& clip) {
            if (clip.mirrored == command.mirrored) return;
            clip.mirrored = command.mirrored;
            std::swap(clip.placement.left, clip.placement.right);
            for (Pose& pose : clip.path) std::swap(pose.placement.left, pose.placement.right);
        });
    }

    void operator()(const SetCrossing& command) {
        each({command.clip}, [&](Clip& clip) { clip.crossing = command.crossing; });
    }

    void operator()(const SetBlend& command) {
        each(command.clips, [&](Clip& clip) { clip.blend = command.blend; });
    }

    void operator()(const SmoothClip& command) {
        for (const auto& member : group(sequence, command.clip)) {
            if (member.clip->id != command.clip) continue;
            Clip clip = *member.clip;
            clip.smooth = command.smooth;
            change(member, clip);
        }
    }

    void operator()(const CoverClip& command) {
        for (const auto& member : group(sequence, command.clip)) {
            if (member.clip->id != command.clip) continue;
            Clip clip = *member.clip;
            if (!clip.cover || !command.cover) throw Rejected{Error::InvalidArgument};
            clip.placement = command.placement;
            clip.cover = command.cover;
            follow(clip, command.path);
            change(member, clip);
        }
    }

    const Track& track(TrackId id) const {
        for (const auto& track : sequence.tracks)
            if (track->id == id) return *track;
        throw Rejected{Error::UnknownTrack};
    }
};

void validate(const Placement& place) {
    const Rational none{0}, whole{1}, most{100}; // far more than any use, and safe to compute with
    for (const Rational& offset : {place.x, place.y})
        if (offset < none - most || offset > most) throw Rejected{Error::InvalidArgument};
    if (place.scale <= none || place.scale > most) throw Rejected{Error::InvalidArgument};
    for (const Rational& side : {place.left, place.top, place.right, place.bottom})
        if (side < none || side >= whole) throw Rejected{Error::InvalidArgument};
    if (place.left >= whole - place.right || place.top >= whole - place.bottom) throw Rejected{Error::InvalidArgument};
    if (place.turn < Rational{-3600} || place.turn > Rational{3600}) throw Rejected{Error::InvalidArgument};
    if (place.opacity < none || place.opacity > whole) throw Rejected{Error::InvalidArgument};
}

void validate(const Sequence& sequence, TrackKind kind, const Clip& clip) {
    if (kind == TrackKind::Audio && clip.placement != Placement{}) throw Rejected{Error::InvalidArgument};
    validate(clip.placement);
    if (clip.text.content.empty() ? clip.text != Text{} : kind != TrackKind::Video) throw Rejected{Error::InvalidArgument};
    if (clip.text.content.size() > 10'000 || clip.text.color > 0xffffff || clip.text.size <= Rational{0} || clip.text.size > Rational{1} ||
        clip.text.font.size() > 200 || clip.text.outline < Rational{0} || clip.text.outline > Rational(1, 2) || clip.text.outlineColor > 0xffffff)
        throw Rejected{Error::InvalidArgument};
    if (const Cover& cover = clip.cover; cover != Cover{}) {
        const Rational none{0};
        Placement placed;
        placed.x = clip.placement.x;
        placed.y = clip.placement.y;
        placed.opacity = clip.placement.opacity;
        if (kind != TrackKind::Video || !clip.text.content.empty() || clip.placement != placed) throw Rejected{Error::InvalidArgument};
        if (cover.width <= none || cover.width > Rational{2} || cover.height <= none || cover.height > Rational{2} ||
            cover.blur < none || cover.blur > Rational(1, 2))
            throw Rejected{Error::InvalidArgument};
    }
    if (clip.grade != Grade{}) {
        if (kind != TrackKind::Video || !clip.text.content.empty() || clip.cover) throw Rejected{Error::InvalidArgument};
        for (const Rational& value : {clip.grade.brightness, clip.grade.contrast, clip.grade.saturation, clip.grade.warmth, clip.grade.noGreen, clip.grade.noBlue, clip.grade.shadows, clip.grade.highlights})
            if (value < Rational{-1} || value > Rational{1}) throw Rejected{Error::InvalidArgument};
        if (clip.grade.noGreen < Rational{0} || clip.grade.noBlue < Rational{0}) throw Rejected{Error::InvalidArgument};
        for (const auto& curve : clip.grade.curves) {
            if (curve.size() == 1 || curve.size() > mostCurvePoints) throw Rejected{Error::InvalidArgument};
            for (std::size_t i = 0; i < curve.size(); ++i) {
                const auto& [from, to] = curve[i];
                if (from < Rational{0} || from > Rational{1} || to < Rational{0} || to > Rational{1} || (i && from <= curve[i - 1].from)) throw Rejected{Error::InvalidArgument};
            }
        }
    }
    if (const Look& look = clip.look; look != Look{}) {
        if (kind != TrackKind::Video || !clip.text.content.empty() || clip.cover) throw Rejected{Error::InvalidArgument};
        if (look.strength <= Rational{0} || look.strength > Rational{1}) throw Rejected{Error::InvalidArgument};
        // Only a name, so that a project from someone else cannot point to another folder.
        const auto forbidden = [](char c) { return static_cast<unsigned char>(c) < 32 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos; };
        if (look.file.empty() || look.file.size() > 255 || look.file.front() == '.' || std::ranges::any_of(look.file, forbidden)) throw Rejected{Error::InvalidArgument};
    }
    if (clip.edge != Edge{}) {
        if (kind != TrackKind::Video || !clip.text.content.empty() || clip.cover) throw Rejected{Error::InvalidArgument};
        if (clip.edge.round < Rational{0} || clip.edge.round > Rational{1} || clip.edge.border < Rational{0} || clip.edge.border > Rational(1, 2) || clip.edge.color > 0xffffff)
            throw Rejected{Error::InvalidArgument};
    }
    if (clip.mirrored && (kind != TrackKind::Video || !clip.text.content.empty() || clip.cover)) throw Rejected{Error::InvalidArgument};
    if (clip.crossing != Crossing::Mix && (kind != TrackKind::Video || clip.crossing < Crossing::Mix || clip.crossing > Crossing::PushUp)) throw Rejected{Error::InvalidArgument};
    if (clip.blend != Blend::Normal && (kind != TrackKind::Video || clip.cover || clip.blend < Blend::Normal || clip.blend > Blend::Overlay)) throw Rejected{Error::InvalidArgument};
    if (clip.smooth && clip.path.empty()) throw Rejected{Error::InvalidArgument};
    if (!clip.path.empty()) {
        const Pose& first = clip.path.front();
        if (clip.path.size() > longestPath || first.placement != clip.placement) throw Rejected{Error::InvalidArgument};
        for (const Pose& pose : clip.path) {
            Clip still = clip;
            still.path.clear();
            still.smooth = false;
            still.placement = pose.placement;
            still.cover.width = pose.width;
            still.cover.height = pose.height;
            if (&pose != &first && pose.at <= (&pose - 1)->at) throw Rejected{Error::InvalidArgument};
            if (&pose == &first && still.cover != clip.cover) throw Rejected{Error::InvalidArgument};
            if (bool(still.cover) != bool(clip.cover)) throw Rejected{Error::InvalidArgument};
            validate(sequence, kind, still);
            const Asset& asset = sequence.assets.at(clip.asset);
            if (pose.at < asset.start || pose.at > asset.end) throw Rejected{Error::OutsideSource};
        }
    }
    const Levels& levels = clip.levels;
    if (kind == TrackKind::Video && (levels.volume != Rational{1} || levels.balance != Rational{0} || levels.lowCut || levels.even != Rational{0} || levels.under || levels.keepPitch || !levels.line.empty() || levels.denoise || levels.tone != Tone{} || levels.space != Space{})) throw Rejected{Error::InvalidArgument};
    if (levels.volume < Rational{0} || levels.volume > Rational{10}) throw Rejected{Error::InvalidArgument};
    if (levels.balance < Rational{-1} || levels.balance > Rational{1}) throw Rejected{Error::InvalidArgument};
    if (levels.denoise < 0 || levels.denoise > 40) throw Rejected{Error::InvalidArgument};
    for (const std::int64_t decibels : {levels.tone.bass, levels.tone.clarity, levels.tone.treble})
        if (decibels < -12 || decibels > 12) throw Rejected{Error::InvalidArgument};
    if (levels.space.amount < 0 || levels.space.amount > 100 || levels.space.room < Room::Small || levels.space.room > Room::Echo) throw Rejected{Error::InvalidArgument};
    if (levels.space.amount == 0 && levels.space != Space{}) throw Rejected{Error::InvalidArgument};
    if (levels.under < 0 || levels.under > 40) throw Rejected{Error::InvalidArgument};
    if (levels.lowCut && (levels.lowCut < 10 || levels.lowCut > 500)) throw Rejected{Error::InvalidArgument};
    if (levels.even < Rational{0} || levels.even > Rational{1} || levels.usual > Rational{0} || levels.usual < Rational{-70}) throw Rejected{Error::InvalidArgument};
    if (levels.even == Rational{0} && levels.usual != Rational{0}) throw Rejected{Error::InvalidArgument};
    if (levels.line.size() > longestPath) throw Rejected{Error::InvalidArgument};
    for (std::size_t i = 0; i < levels.line.size(); ++i) {
        const auto& [at, volume] = levels.line[i];
        if (volume < Rational{0} || volume > Rational{10} || (i && at <= levels.line[i - 1].at)) throw Rejected{Error::InvalidArgument};
        const auto source = sequence.assets.find(clip.asset);
        if (source == sequence.assets.end()) throw Rejected{Error::UnknownAsset};
        if (at < source->second.start || at > source->second.end) throw Rejected{Error::OutsideSource};
    }
    if (clip.frames.start < 0) throw Rejected{Error::BeforeStart};
    if (clip.frames.empty()) throw Rejected{Error::EmptyClip};
    const std::int64_t length = clip.frames.end - clip.frames.start;
    if (levels.fadeIn < 0 || levels.fadeOut < 0 || levels.fadeIn > length || levels.fadeOut > length - levels.fadeIn)
        throw Rejected{Error::InvalidArgument};
    if (levels.crossfade < 0 || levels.crossfade > length - levels.fadeOut || (levels.crossfade && levels.fadeIn))
        throw Rejected{Error::InvalidArgument};
    if (clip.speed <= Rational{0} || endSpeed(clip) <= Rational{0}) throw Rejected{Error::InvalidArgument};
    const auto asset = sequence.assets.find(clip.asset);
    if (asset == sequence.assets.end()) throw Rejected{Error::UnknownAsset};
    const Rational end = clip.sourceIn + sourceSpan(sequence, clip, length);
    if (clip.sourceIn < asset->second.start || end > asset->second.end)
        throw Rejected{Error::OutsideSource};
}

std::vector<Range> dirtyRanges(const std::vector<ClipChange>& changes, const Sequence& base, const Sequence& next) {
    std::vector<Range> ranges;
    // The end of a clip can show in a crossfade to the one after it.
    const auto after = [&](const Sequence& sequence, TrackId id, const Clip& changedClip) {
        for (const auto& track : sequence.tracks)
            if (track->id == id) {
                const auto clip = std::partition_point(track->clips.begin(), track->clips.end(),
                                                       [&](const Clip& c) { return c.frames.start < changedClip.frames.end; });
                if (clip != track->clips.end() && clip->frames.start == changedClip.frames.end && clip->levels.crossfade)
                    ranges.push_back({clip->frames.start, clip->frames.start + clip->levels.crossfade});
            }
    };
    for (const auto& change : changes) {
        if (change.before) {
            ranges.push_back(change.before->frames);
            after(base, change.track, *change.before);
        }
        if (change.after) {
            ranges.push_back(change.after->frames);
            after(next, change.track, *change.after);
        }
    }
    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.start < b.start; });
    std::vector<Range> merged;
    for (const auto& range : ranges) {
        if (!merged.empty() && range.start <= merged.back().end)
            merged.back().end = std::max(merged.back().end, range.end);
        else
            merged.push_back(range);
    }
    return merged;
}

void sortWithoutOverlap(std::vector<Clip>& clips) {
    std::sort(clips.begin(), clips.end(),
              [](const Clip& a, const Clip& b) { return a.frames.start < b.frames.start; });
    for (std::size_t i = 1; i < clips.size(); ++i)
        if (clips[i].frames.start < clips[i - 1].frames.end) throw Rejected{Error::Overlap};
}

Sequence changed(const Sequence& base, const std::vector<ClipChange>& changes) {
    Sequence next = base;
    std::size_t placed = 0;
    for (auto& shared : next.tracks) {
        const TrackId id = shared->id;
        if (std::none_of(changes.begin(), changes.end(), [&](const auto& c) { return c.track == id; }))
            continue;
        if (shared->state.locked) throw Rejected{Error::LockedTrack};
        auto track = std::make_shared<Track>(*shared);
        // Closing a gap can change every clip, so each one is looked up by its id.
        std::map<std::uint64_t, const Clip*> old;
        for (const auto& change : changes) {
            if (change.track != id) continue;
            ++placed;
            if (change.before && !old.emplace(change.before->id.value, &*change.before).second) throw Rejected{Error::UnknownClip};
        }
        const auto erased = std::erase_if(track->clips, [&](const Clip& clip) {
            const auto found = old.find(clip.id.value);
            return found != old.end() && *found->second == clip;
        });
        if (erased != old.size()) throw Rejected{Error::UnknownClip};
        for (const auto& change : changes) {
            if (change.track != id || !change.after) continue;
            validate(base, track->kind, *change.after);
            track->clips.push_back(*change.after);
        }
        sortWithoutOverlap(track->clips);
        shared = std::move(track);
    }
    if (placed != changes.size()) throw Rejected{Error::UnknownTrack};
    return next;
}

std::vector<ClipChange> inverse(std::vector<ClipChange> changes) {
    for (auto& change : changes) std::swap(change.before, change.after);
    return changes;
}

class Hash {
public:
    void add(std::uint64_t value) {
        for (int shift = 0; shift < 64; shift += 8) {
            state_ ^= (value >> shift) & 0xff;
            state_ *= 0x100000001b3;
        }
    }
    void add(std::int64_t value) { add(static_cast<std::uint64_t>(value)); }
    void add(const Rational& value) {
        add(value.num());
        add(value.den());
    }
    void add(const Placement& place) {
        for (const Rational& value : {place.x, place.y, place.scale, place.left, place.top, place.right, place.bottom, place.opacity, place.turn})
            add(value);
    }
    std::uint64_t value() const { return state_; }

private:
    std::uint64_t state_ = 0xcbf29ce484222325; // FNV-1a, for comparison and not for security
};

} // namespace

Clip styled(TrackKind kind, Clip clip, const std::vector<std::pair<TrackKind, Clip>>& like) {
    const auto sort = [](TrackKind track, const Clip& c) { return std::tuple{track, !c.text.content.empty(), bool(c.cover)}; };
    const auto found = std::ranges::find_if(like, [&](const auto& other) { return sort(other.first, other.second) == sort(kind, clip); });
    if (found == like.end()) return clip;
    const Clip& from = found->second;
    const bool same = from.asset == clip.asset;
    if (kind == TrackKind::Audio) {
        Levels levels = from.levels;
        levels.fadeIn = clip.levels.fadeIn;
        levels.fadeOut = clip.levels.fadeOut;
        levels.crossfade = clip.levels.crossfade;
        levels.keepPitch = clip.levels.keepPitch;
        levels.line = clip.levels.line;
        if (!same) {
            levels.even = clip.levels.even;
            levels.usual = clip.levels.usual;
        }
        clip.levels = levels;
        return clip;
    }
    clip.placement = from.placement;
    clip.path = same ? from.path : std::vector<Pose>{};
    clip.smooth = same && from.smooth;
    clip.grade = from.grade;
    clip.look = from.look;
    clip.blend = from.blend;
    clip.mirrored = from.mirrored;
    clip.edge = from.edge;
    clip.cover = from.cover;
    const std::string content = std::move(clip.text.content);
    clip.text = from.text;
    clip.text.content = content;
    return clip;
}

std::int64_t lengthOf(const Sequence& sequence) {
    std::int64_t end = 0;
    for (const auto& track : sequence.tracks)
        if (!track->clips.empty()) end = std::max(end, track->clips.back().frames.end);
    return end;
}

std::optional<Range> gapAt(const Track& track, std::int64_t frame) {
    const auto next = std::partition_point(track.clips.begin(), track.clips.end(), [&](const Clip& clip) { return clip.frames.end <= frame; });
    if (frame < 0 || next == track.clips.end() || next->frames.start <= frame) return std::nullopt;
    return Range{next == track.clips.begin() ? 0 : std::prev(next)->frames.end, next->frames.start};
}

bool active(const Sequence& sequence, const Track& track) {
    if (track.state.muted) return false;
    return track.state.solo || std::none_of(sequence.tracks.begin(), sequence.tracks.end(), [&](const auto& other) {
        return other->kind == track.kind && other->state.solo;
    });
}

Rational sourceSpan(const Sequence& sequence, const Clip& clip, std::int64_t frames) {
    if (clip.ramp == Rational{0}) return Rational{frames} / sequence.rate * clip.speed;
    // The middle of the speeds at both ends of those frames.
    const Rational first = clip.reversed ? endSpeed(clip) : clip.speed, ramp = clip.reversed ? Rational{0} - clip.ramp : clip.ramp;
    return Rational{frames} / sequence.rate * (first + ramp * Rational{frames} / Rational{2});
}

Rational endSpeed(const Clip& clip) { return clip.speed + clip.ramp * Rational{clip.frames.end - clip.frames.start}; }

double sourceAt(const Sequence& sequence, const Clip& clip, double moment) {
    const double length = static_cast<double>(clip.frames.end - clip.frames.start), count = clip.reversed ? length - moment : moment;
    const double first = real(clip.reversed ? endSpeed(clip) : clip.speed), ramp = clip.reversed ? -real(clip.ramp) : real(clip.ramp);
    return real(clip.sourceIn) + count * (first + ramp * count / 2) / real(sequence.rate);
}

std::int64_t longer(const Sequence& sequence, const Clip& clip, bool end, const Rational& seconds) {
    const Rational speed = end ? endSpeed(clip) : clip.speed, ramp = end ? clip.ramp : Rational{0} - clip.ramp;
    if (ramp == Rational{0}) return floor(seconds * sequence.rate / speed);
    const std::int64_t length = clip.frames.end - clip.frames.start;
    const auto used = [&](std::int64_t frames) {
        return end != clip.reversed ? sourceSpan(sequence, clip, length + frames) - sourceSpan(sequence, clip, length) : Rational{0} - sourceSpan(sequence, clip, -frames);
    };
    std::int64_t low = 0, high = std::max<std::int64_t>(0, floor(((ramp < Rational{0} ? Rational(1, 10) : Rational{10}) - speed) / ramp));
    while (low < high) {
        const std::int64_t middle = high - (high - low) / 2;
        if (used(middle) <= seconds) low = middle;
        else high = middle - 1;
    }
    return low;
}

Rational pictureTime(const Sequence& sequence, const Clip& clip, std::int64_t frame) {
    const Rational start = clip.sourceIn + sourceSpan(sequence, clip, clip.reversed ? clip.frames.end - 1 - frame : frame - clip.frames.start);
    // The middle of the frame, because containers round timestamps. Of a faster
    // clip, near the edge that comes first: at double speed the middle lies
    // exactly between two pictures, and the rounding would choose one of them.
    const std::int64_t next = (clip.reversed ? clip.frames.end - 1 - frame : frame - clip.frames.start) + 1;
    const Rational length = clip.sourceIn + sourceSpan(sequence, clip, next) - start, speed = length * sequence.rate;
    const Rational into = speed > Rational{1} ? length / speed * Rational(3, 8) : length / Rational{2};
    return clip.reversed ? start + length - into : start + into;
}

bool held(const Clip& clip) { return clip.speed < Rational(1, 1000) && clip.ramp == Rational{0}; }

std::int64_t crossfade(const Sequence& sequence, const Clip* before, const Clip& clip) {
    if (!clip.levels.crossfade || !before || before->frames.end != clip.frames.start || before->levels.fadeOut) return 0;
    const Asset& asset = sequence.assets.at(before->asset);
    const Rational end = before->sourceIn + sourceSpan(sequence, *before, before->frames.end - before->frames.start);
    const Rational rest = before->reversed ? before->sourceIn - asset.start : asset.end - end;
    return std::min(clip.levels.crossfade, longer(sequence, *before, true, rest));
}

double faded(const Clip& clip, double moment) {
    const double left = static_cast<double>(clip.frames.end - clip.frames.start) - moment;
    double share = 1;
    if (clip.levels.fadeIn > 0) share = std::min(share, moment / static_cast<double>(clip.levels.fadeIn));
    if (clip.levels.fadeOut > 0) share = std::min(share, left / static_cast<double>(clip.levels.fadeOut));
    return std::max(0., share);
}

namespace {

// Source time shown during a frame.
std::pair<Rational, Rational> shownAt(const Sequence& sequence, const Clip& clip, std::int64_t frame) {
    const std::int64_t index = clip.reversed ? checkedSub(clip.frames.end, frame) - 1 : checkedSub(frame, clip.frames.start);
    const Rational start = clip.sourceIn + sourceSpan(sequence, clip, index);
    return {start, clip.sourceIn + sourceSpan(sequence, clip, index + 1)};
}

constexpr std::pair<Rational Pose::*, Rational Placement::*> moving[] = {
    {nullptr, &Placement::x}, {nullptr, &Placement::y}, {nullptr, &Placement::scale}, {nullptr, &Placement::opacity},
    {nullptr, &Placement::left}, {nullptr, &Placement::top}, {nullptr, &Placement::right}, {nullptr, &Placement::bottom}, {nullptr, &Placement::turn},
    {&Pose::width, nullptr}, {&Pose::height, nullptr}};

} // namespace

Clip posed(const Sequence& sequence, const Clip& clip, std::int64_t frame) {
    Clip still = clip;
    still.path.clear();
    still.smooth = false;
    if (clip.path.empty()) return still;
    const auto [from, to] = shownAt(sequence, clip, frame);
    const Rational middle = (from + to) / Rational{2};
    const auto after = std::partition_point(clip.path.begin(), clip.path.end(), [&](const Pose& pose) { return pose.at <= middle; });
    Pose now = after == clip.path.begin() ? *after : *std::prev(after);
    if (after != clip.path.begin() && after != clip.path.end() && now.at != middle) { // exact at a point
        double share = real(middle - now.at) / real(after->at - now.at);
        if (clip.smooth) share *= share * (3 - 2 * share); // no speed at either end
        for (const auto& [own, placed] : moving) {
            Rational& value = own ? now.*own : now.placement.*placed;
            const Rational& next = own ? (*after).*own : after->placement.*placed;
            if (value == next) continue; // stays exact
            // Downward, so that two crops never add up to the whole picture. Never zero
            // for a size, which has to stay above it.
            const double step = std::floor((real(value) + (real(next) - real(value)) * share) * (1 << 20));
            const bool size = own || placed == &Placement::scale;
            value = Rational(std::max<std::int64_t>(size ? 1 : std::numeric_limits<std::int64_t>::min(), static_cast<std::int64_t>(step)), 1 << 20);
        }
    }
    still.placement = now.placement;
    if (still.cover) {
        still.cover.width = now.width;
        still.cover.height = now.height;
    }
    return still;
}

std::vector<Pose> withoutPose(const Sequence& sequence, const Clip& clip, std::int64_t frame) {
    const auto shown = shownAt(sequence, clip, frame);
    std::vector<Pose> path = clip.path;
    std::erase_if(path, [&](const Pose& pose) { return pose.at >= shown.first && pose.at < shown.second; });
    return path;
}

std::vector<Pose> withPose(const Sequence& sequence, const Clip& clip, std::int64_t frame, const Placement& placement, const Cover& cover) {
    const auto [from, to] = shownAt(sequence, clip, frame);
    std::vector<Pose> path = withoutPose(sequence, clip, frame);
    const Pose pose{(from + to) / Rational{2}, placement, cover.width, cover.height};
    path.insert(std::partition_point(path.begin(), path.end(), [&](const Pose& other) { return other.at < pose.at; }), pose);
    return path;
}

std::int64_t frameOf(const Sequence& sequence, const Clip& clip, const Rational& at) {
    std::int64_t index = 0;
    const Rational into = at - clip.sourceIn;
    const std::int64_t length = clip.frames.end - clip.frames.start;
    if (clip.ramp == Rational{0}) {
        index = floor(into * sequence.rate / clip.speed);
    } else if (into < Rational{0}) { // outside, as if the speed stayed
        index = floor(into * sequence.rate / (clip.reversed ? endSpeed(clip) : clip.speed));
    } else if (const Rational past = into - sourceSpan(sequence, clip, length); past >= Rational{0}) {
        index = length + floor(past * sequence.rate / (clip.reversed ? clip.speed : endSpeed(clip)));
    } else {
        std::int64_t high = length - 1; // the last frame that has begun
        while (index < high) {
            const std::int64_t middle = high - (high - index) / 2;
            if (sourceSpan(sequence, clip, middle) <= into) index = middle;
            else high = middle - 1;
        }
    }
    return clip.reversed ? clip.frames.end - 1 - index : clip.frames.start + index;
}

std::vector<VolumePoint> withoutVolume(const Sequence& sequence, const Clip& clip, std::int64_t frame) {
    const auto shown = shownAt(sequence, clip, frame);
    std::vector<VolumePoint> line = clip.levels.line;
    std::erase_if(line, [&](const VolumePoint& point) { return point.at >= shown.first && point.at < shown.second; });
    return line;
}

std::vector<VolumePoint> withVolume(const Sequence& sequence, const Clip& clip, std::int64_t frame, const Rational& volume) {
    const auto [from, to] = shownAt(sequence, clip, frame);
    std::vector<VolumePoint> line = withoutVolume(sequence, clip, frame);
    const VolumePoint point{(from + to) / Rational{2}, volume};
    line.insert(std::partition_point(line.begin(), line.end(), [&](const VolumePoint& other) { return other.at < point.at; }), point);
    return line;
}

std::vector<std::pair<double, double>> volumeLine(const Clip& clip) {
    std::vector<std::pair<double, double>> line;
    for (const VolumePoint& point : clip.levels.line) line.emplace_back(real(point.at), real(point.volume));
    return line;
}

double along(const std::vector<std::pair<double, double>>& line, double moment) {
    if (line.empty()) return 1;
    const auto after = std::partition_point(line.begin(), line.end(), [&](const auto& point) { return point.first <= moment; });
    if (after == line.begin()) return after->second;
    const auto before = std::prev(after);
    if (after == line.end()) return before->second;
    return before->second + (after->second - before->second) * (moment - before->first) / (after->first - before->first);
}

bool equal(const Sequence& a, const Sequence& b) {
    return a.rate == b.rate && a.sampleRate == b.sampleRate && a.width == b.width && a.height == b.height && a.assets == b.assets && a.markers == b.markers &&
           std::equal(a.tracks.begin(), a.tracks.end(), b.tracks.begin(), b.tracks.end(),
                      [](const auto& x, const auto& y) { return x == y || *x == *y; });
}

std::uint64_t digest(const Sequence& sequence) {
    Hash hash;
    hash.add(sequence.rate);
    hash.add(std::int64_t{sequence.sampleRate});
    hash.add(std::int64_t{sequence.width});
    hash.add(std::int64_t{sequence.height});
    hash.add(std::uint64_t{sequence.assets.size()});
    for (const auto& [id, asset] : sequence.assets) {
        hash.add(id.value);
        hash.add(asset.start);
        hash.add(asset.end);
        hash.add(std::uint64_t{asset.file.size()});
        for (const char c : asset.file) hash.add(std::uint64_t{static_cast<unsigned char>(c)});
        hash.add(std::int64_t{asset.stream});
    }
    hash.add(std::uint64_t{sequence.tracks.size()});
    for (const auto& track : sequence.tracks) {
        hash.add(track->id.value);
        hash.add(std::uint64_t{track->kind == TrackKind::Audio});
        hash.add(std::uint64_t{track->state.locked});
        hash.add(std::uint64_t{track->state.muted});
        hash.add(std::uint64_t{track->state.solo});
        hash.add(std::uint64_t{track->clips.size()});
        for (const auto& clip : track->clips) {
            hash.add(clip.id.value);
            hash.add(clip.link.value);
            hash.add(clip.asset.value);
            hash.add(clip.frames.start);
            hash.add(clip.frames.end);
            hash.add(clip.sourceIn);
            hash.add(clip.speed);
            hash.add(clip.ramp);
            hash.add(std::uint64_t{clip.reversed});
            hash.add(clip.placement);
            hash.add(clip.levels.volume);
            hash.add(clip.levels.fadeIn);
            hash.add(clip.levels.fadeOut);
            hash.add(clip.levels.crossfade);
            hash.add(clip.levels.balance);
            hash.add(clip.levels.lowCut);
            hash.add(clip.levels.even);
            hash.add(clip.levels.usual);
            hash.add(clip.levels.under);
            hash.add(std::uint64_t{clip.levels.keepPitch});
            hash.add(clip.levels.denoise);
            for (const std::int64_t decibels : {clip.levels.tone.bass, clip.levels.tone.clarity, clip.levels.tone.treble}) hash.add(decibels);
            hash.add(static_cast<std::uint64_t>(clip.levels.space.room));
            hash.add(clip.levels.space.amount);
            hash.add(std::uint64_t{clip.levels.line.size()});
            for (const VolumePoint& point : clip.levels.line) {
                hash.add(point.at);
                hash.add(point.volume);
            }
            hash.add(std::uint64_t{clip.text.content.size()});
            for (const char c : clip.text.content) hash.add(std::uint64_t{static_cast<unsigned char>(c)});
            hash.add(clip.text.size);
            hash.add(std::uint64_t{clip.text.color});
            hash.add(std::uint64_t{clip.text.box});
            hash.add(std::uint64_t{clip.text.font.size()});
            for (const char c : clip.text.font) hash.add(std::uint64_t{static_cast<unsigned char>(c)});
            hash.add(std::uint64_t{clip.text.bold});
            hash.add(clip.text.outline);
            hash.add(std::uint64_t{clip.text.outlineColor});
            for (const Rational& value : {clip.cover.width, clip.cover.height, clip.cover.blur}) hash.add(value);
            hash.add(std::uint64_t{clip.smooth});
            for (const Rational& value : {clip.grade.brightness, clip.grade.contrast, clip.grade.saturation, clip.grade.warmth, clip.grade.noGreen, clip.grade.noBlue, clip.grade.shadows, clip.grade.highlights}) hash.add(value);
            for (const auto& curve : clip.grade.curves) {
                hash.add(std::uint64_t{curve.size()});
                for (const auto& [from, to] : curve) {
                    hash.add(from);
                    hash.add(to);
                }
            }
            hash.add(static_cast<std::uint64_t>(clip.blend));
            hash.add(static_cast<std::uint64_t>(clip.crossing));
            hash.add(static_cast<std::uint64_t>(clip.mirrored));
            hash.add(clip.edge.round);
            hash.add(clip.edge.border);
            hash.add(std::uint64_t{clip.edge.color});
            hash.add(std::uint64_t{clip.look.file.size()});
            for (const char c : clip.look.file) hash.add(std::uint64_t{static_cast<unsigned char>(c)});
            hash.add(clip.look.strength);
            hash.add(std::uint64_t{clip.path.size()});
            for (const Pose& pose : clip.path) {
                hash.add(pose.at);
                hash.add(pose.placement);
                hash.add(pose.width);
                hash.add(pose.height);
            }
        }
    }
    for (const auto& [frame, name] : sequence.markers) {
        hash.add(frame);
        hash.add(std::uint64_t{name.size()});
        for (const char c : name) hash.add(std::uint64_t{static_cast<unsigned char>(c)});
    }
    return hash.value();
}

bool possibleCanvas(std::int32_t width, std::int32_t height) {
    const auto fits = [](std::int32_t side) { return side >= 16 && side <= 16384 && side % 2 == 0; };
    return fits(width) && fits(height);
}

Result<Session> Session::create(Rational rate, std::int32_t sampleRate, std::size_t maxHistory) {
    if (rate <= Rational{0} || sampleRate <= 0) return Error::InvalidArgument;
    Session session;
    session.maxHistory_ = maxHistory;
    session.current_ = std::make_shared<const Sequence>(Sequence{.rate = rate, .sampleRate = sampleRate, .assets = {}, .tracks = {}});
    return session;
}

Result<Session> Session::restore(Sequence sequence, std::uint64_t revision, std::uint64_t nextId,
                                 std::size_t maxHistory) {
    auto session = create(sequence.rate, sequence.sampleRate, maxHistory);
    if (!session) return session.error();
    if (!possibleCanvas(sequence.width, sequence.height)) return Error::InvalidArgument;
    for (const auto& [frame, name] : sequence.markers)
        if (frame < 0 || name.size() > longestName) return Error::InvalidArgument;
    std::set<std::uint64_t> ids;
    const auto claim = [&](std::uint64_t id) {
        if (id == 0 || id >= nextId || !ids.insert(id).second) throw Rejected{Error::InvalidArgument};
    };
    try {
        for (const auto& [id, asset] : sequence.assets) {
            claim(id.value);
            if (asset.end <= asset.start || asset.stream < 0) throw Rejected{Error::InvalidArgument};
        }
        for (auto& shared : sequence.tracks) {
            claim(shared->id.value);
            auto track = std::make_shared<Track>(*shared);
            for (const auto& clip : track->clips) {
                claim(clip.id.value);
                if (clip.link.value >= nextId) throw Rejected{Error::InvalidArgument};
                validate(sequence, track->kind, clip);
            }
            sortWithoutOverlap(track->clips);
            shared = std::move(track);
        }
    } catch (const Rejected& rejected) {
        return rejected.error;
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
    Session result = std::move(session).value();
    result.current_ = std::make_shared<const Sequence>(std::move(sequence));
    result.revision_ = revision;
    result.nextId_ = nextId;
    return result;
}

Result<ChangeSet> Session::replay(std::vector<ClipChange> changes, std::uint64_t nextId) {
    if (nextId < nextId_ || changes.empty()) return Error::InvalidArgument;
    for (const auto& change : changes)
        if (change.after && (!change.after->id || change.after->id.value >= nextId || change.after->link.value >= nextId))
            return Error::InvalidArgument;
    undo_.clear();
    redo_.clear();
    return commit(std::move(changes), nextId);
}

Result<AssetId> Session::addAsset(Asset asset) {
    if (asset.end <= asset.start || asset.stream < 0) return Error::InvalidArgument;
    Sequence next = *current_;
    const AssetId id{nextId_++};
    next.assets.emplace(id, asset);
    current_ = std::make_shared<const Sequence>(std::move(next));
    ++revision_;
    return id;
}

TrackId Session::addTrack(TrackKind kind) {
    Sequence next = *current_;
    const TrackId id{nextId_++};
    next.tracks.push_back(std::make_shared<const Track>(Track{id, kind, {}, {}}));
    current_ = std::make_shared<const Sequence>(std::move(next));
    ++revision_;
    return id;
}

Result<std::uint64_t> Session::setState(TrackId id, TrackState state) {
    Sequence next = *current_;
    for (auto& shared : next.tracks) {
        if (shared->id != id) continue;
        auto track = std::make_shared<Track>(*shared);
        track->state = state;
        shared = std::move(track);
        current_ = std::make_shared<const Sequence>(std::move(next));
        return ++revision_;
    }
    return Error::UnknownTrack;
}

Result<std::uint64_t> Session::setSource(AssetId id, std::string file, int stream) {
    if (stream < 0) return Error::InvalidArgument;
    Sequence next = *current_;
    const auto asset = next.assets.find(id);
    if (asset == next.assets.end()) return Error::UnknownAsset;
    asset->second.file = std::move(file);
    asset->second.stream = stream;
    current_ = std::make_shared<const Sequence>(std::move(next));
    return ++revision_;
}

Result<std::uint64_t> Session::setMarker(std::int64_t frame, std::optional<std::string> name) {
    if (frame < 0 || (name && name->size() > longestName)) return Error::InvalidArgument;
    Sequence next = *current_;
    if (name) next.markers.insert_or_assign(frame, std::move(*name));
    else next.markers.erase(frame);
    current_ = std::make_shared<const Sequence>(std::move(next));
    return ++revision_;
}

Result<std::uint64_t> Session::setCanvas(std::int32_t width, std::int32_t height) {
    if (!possibleCanvas(width, height)) return Error::InvalidArgument;
    Sequence next = *current_;
    next.width = width;
    next.height = height;
    current_ = std::make_shared<const Sequence>(std::move(next));
    return ++revision_;
}

Result<ChangeSet> Session::commit(Changes changes, std::uint64_t nextId) {
    try {
        auto next = std::make_shared<const Sequence>(changed(*current_, changes));
        ChangeSet result{revision_ + 1, std::move(changes), {}};
        result.dirty = dirtyRanges(result.clips, *current_, *next);
        current_ = std::move(next);
        nextId_ = nextId;
        ++revision_;
        return result;
    } catch (const Rejected& rejected) {
        return rejected.error;
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
}

Result<ChangeSet> Session::apply(std::uint64_t base, const Command& command) {
    if (base != revision_) return Error::StaleRevision;
    std::uint64_t nextId = nextId_;
    Builder builder{*current_, nextId, {}};
    try {
        std::visit(builder, command);
    } catch (const Rejected& rejected) {
        return rejected.error;
    } catch (const std::overflow_error&) {
        return Error::Overflow;
    }
    auto result = commit(std::move(builder.changes), nextId);
    if (result) {
        redo_.clear();
        undo_.push_back(result->clips);
        if (undo_.size() > maxHistory_) undo_.pop_front();
    }
    return result;
}

Result<ChangeSet> Session::undo(std::uint64_t base) {
    if (base != revision_) return Error::StaleRevision;
    if (undo_.empty()) return Error::NothingToUndo;
    auto result = commit(inverse(undo_.back()), nextId_);
    if (result) {
        redo_.push_back(std::move(undo_.back()));
        undo_.pop_back();
    }
    return result;
}

Result<ChangeSet> Session::redo(std::uint64_t base) {
    if (base != revision_) return Error::StaleRevision;
    if (redo_.empty()) return Error::NothingToRedo;
    auto result = commit(redo_.back(), nextId_);
    if (result) {
        undo_.push_back(std::move(redo_.back()));
        redo_.pop_back();
    }
    return result;
}

} // namespace librestory
