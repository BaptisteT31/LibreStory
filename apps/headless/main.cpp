// SPDX-License-Identifier: GPL-3.0-only
// Reads edit commands from standard input and prints one result per line.
// Used for inspection and for comparing the core with an independent model.
#include <exception>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

#include "core/edit/session.hpp"
#include "core/plan/plan.hpp"

using namespace librestory;

namespace {

constexpr const char* help = R"(One command per line. Times are exact: 7, -1/2 or 30000/1001.
  sequence RATE HZ                  start a session
  asset START END                   seconds, prints the id
  track video|audio                 prints the id
  link                              prints a new link id
  insert TRACK ASSET START END SOURCE_IN SPEED forward|reverse LINK  [; TRACK ...]
  remove CLIP | close CLIP | gap TRACK AT
  move CLIP FRAMES | split CLIP AT | slip CLIP SECONDS
  ramp CLIP FROM TO
  head CLIP FRAMES | tail CLIP FRAMES | roll CLIP FRAMES
  lock TRACK on|off | undo | redo
  dump | digest | plan START END | boundary FRAME RATE HZ
)";

template <class T>
T read(std::istream& in) {
    T value;
    if (!(in >> value)) throw std::invalid_argument("Missing or invalid argument");
    return value;
}

Rational rational(std::istream& in) {
    const auto text = read<std::string>(in);
    std::size_t used = 0;
    const std::int64_t num = std::stoll(text, &used);
    if (used == text.size()) return {num};
    if (text[used] != '/') throw std::invalid_argument("Invalid time");
    const std::string rest = text.substr(used + 1);
    const std::int64_t den = std::stoll(rest, &used);
    if (used != rest.size()) throw std::invalid_argument("Invalid time");
    return {num, den};
}

std::ostream& operator<<(std::ostream& out, const Rational& value) {
    return out << value.num() << '/' << value.den();
}

ClipId clipId(std::istream& in) { return {read<std::uint64_t>(in)}; }

std::vector<InsertClip> inserts(std::istream& in) {
    std::vector<InsertClip> result;
    std::string separator;
    do {
        InsertClip insert;
        insert.track = {read<std::uint64_t>(in)};
        insert.clip.asset = {read<std::uint64_t>(in)};
        insert.clip.frames.start = read<std::int64_t>(in);
        insert.clip.frames.end = read<std::int64_t>(in);
        insert.clip.sourceIn = rational(in);
        insert.clip.speed = rational(in);
        insert.clip.reversed = read<std::string>(in) == "reverse";
        insert.clip.link = {read<std::uint64_t>(in)};
        result.push_back(insert);
    } while (in >> separator && separator == ";");
    return result;
}

void print(const Result<ChangeSet>& result) {
    if (!result) {
        std::cout << "error " << name(result.error()) << '\n';
        return;
    }
    std::cout << "ok";
    for (const auto& range : result->dirty) std::cout << ' ' << range.start << ':' << range.end;
    std::cout << '\n';
}

void dump(const Sequence& sequence) {
    for (const auto& track : sequence.tracks)
        for (const auto& clip : track->clips)
            std::cout << "clip " << track->id.value << ' ' << clip.id.value << ' ' << clip.link.value << ' '
                      << clip.asset.value << ' ' << clip.frames.start << ' ' << clip.frames.end << ' '
                      << clip.sourceIn << ' ' << clip.speed << ' ' << (clip.reversed ? "reverse" : "forward") << '\n';
    std::cout << "end\n";
}

void printPlan(const Sequence& sequence, Range range) {
    const auto plan = Plan::compile(sequence, range);
    if (!plan) {
        std::cout << "error " << name(plan.error()) << '\n';
        return;
    }
    for (std::int64_t frame = range.start; frame < range.end; ++frame) {
        const Span* span = (*plan)->at(frame);
        const auto samples = (*plan)->samples(frame);
        if (!samples) throw std::logic_error("A compiled plan has valid sample ranges");
        std::cout << "frame " << frame << ' ' << samples->start << ' ' << samples->end;
        for (const auto* layers : {&span->video, &span->audio})
            for (const auto& layer : *layers) {
                const auto source = (*plan)->source(layer.clip, frame);
                std::cout << ' ' << layer.clip.id.value << '@' << source.start << ':' << source.end;
            }
        std::cout << '\n';
    }
    std::cout << "end\n";
}

Session create(std::istream& in) {
    const Rational rate = rational(in);
    auto session = Session::create(rate, read<std::int32_t>(in));
    if (!session) throw std::invalid_argument("Invalid sequence");
    return *session;
}

void execute(Session& session, const std::string& verb, std::istream& in) {
    const auto apply = [&](Command command) { print(session.apply(session.revision(), command)); };
    if (verb == "sequence") {
        session = create(in);
        std::cout << "ok\n";
    } else if (verb == "asset") {
        const Rational start = rational(in);
        const auto id = session.addAsset({start, rational(in)});
        if (id) std::cout << id->value << '\n';
        else std::cout << "error " << name(id.error()) << '\n';
    } else if (verb == "track") {
        const auto kind = read<std::string>(in);
        if (kind != "video" && kind != "audio") throw std::invalid_argument("Unknown track kind");
        std::cout << session.addTrack(kind == "audio" ? TrackKind::Audio : TrackKind::Video).value << '\n';
    } else if (verb == "link") std::cout << session.newLink().value << '\n';
    else if (verb == "insert") apply(inserts(in));
    else if (verb == "remove") apply(RemoveClip{clipId(in)});
    else if (verb == "close") apply(RemoveClip{clipId(in), true});
    else if (verb == "gap") { const TrackId id{read<std::uint64_t>(in)}; apply(CloseGap{id, read<std::int64_t>(in)}); }
    else if (verb == "move") { const auto id = clipId(in); apply(MoveClip{id, read<std::int64_t>(in)}); }
    else if (verb == "split") { const auto id = clipId(in); apply(SplitClip{id, read<std::int64_t>(in)}); }
    else if (verb == "head") { const auto id = clipId(in); apply(TrimHead{id, read<std::int64_t>(in)}); }
    else if (verb == "tail") { const auto id = clipId(in); apply(TrimTail{id, read<std::int64_t>(in)}); }
    else if (verb == "roll") { const auto id = clipId(in); apply(RollTail{id, read<std::int64_t>(in)}); }
    else if (verb == "slide") { const auto id = clipId(in); apply(SlideClip{id, read<std::int64_t>(in)}); }
    else if (verb == "slip") { const auto id = clipId(in); apply(SlipClip{id, rational(in)}); }
    else if (verb == "cut") { const auto id = clipId(in); std::vector<Range> parts; while (in >> std::ws && !in.eof()) { const auto start = read<std::int64_t>(in); parts.push_back({start, read<std::int64_t>(in)}); } apply(CutParts{id, parts}); }
    else if (verb == "speed") { const auto id = clipId(in); const Rational speed = rational(in); apply(SpeedClip{id, speed, read<std::string>(in) == "reverse"}); }
    else if (verb == "ramp") { const auto id = clipId(in); const Rational from = rational(in); apply(RampClip{id, from, rational(in)}); }
    else if (verb == "lock" || verb == "mute" || verb == "solo") {
        const TrackId id{read<std::uint64_t>(in)};
        TrackState state;
        for (const auto& track : session.snapshot()->tracks)
            if (track->id == id) state = track->state;
        (verb == "lock" ? state.locked : verb == "mute" ? state.muted : state.solo) = read<std::string>(in) == "on";
        const auto result = session.setState(id, state);
        if (result) std::cout << "ok\n";
        else std::cout << "error " << name(result.error()) << '\n';
    } else if (verb == "undo") print(session.undo(session.revision()));
    else if (verb == "redo") print(session.redo(session.revision()));
    else if (verb == "dump") dump(*session.snapshot());
    else if (verb == "digest") std::cout << digest(*session.snapshot()) << '\n';
    else if (verb == "plan") {
        const auto start = read<std::int64_t>(in);
        printPlan(*session.snapshot(), {start, read<std::int64_t>(in)});
    } else if (verb == "boundary") {
        const auto frame = read<std::int64_t>(in);
        const Rational rate = rational(in);
        const auto sample = sampleBoundary(frame, rate, read<std::int32_t>(in));
        if (sample) std::cout << *sample << '\n';
        else std::cout << "error " << name(sample.error()) << '\n';
    } else throw std::invalid_argument("Unknown command: " + verb);
}

} // namespace

int main(int argc, char**) {
    if (argc > 1) {
        std::cout << help;
        return 0;
    }
    std::string line;
    std::size_t number = 0;
    try {
        std::istringstream defaults("30000/1001 48000");
        Session session = create(defaults);
        while (std::getline(std::cin, line)) {
            ++number;
            std::istringstream in(line);
            std::string verb;
            if (in >> verb && verb[0] != '#') execute(session, verb, in);
        }
    } catch (const std::exception& error) {
        std::cerr << "line " << number << ": " << error.what() << '\n';
        return 2;
    }
    return 0;
}
