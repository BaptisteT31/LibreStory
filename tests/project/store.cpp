// SPDX-License-Identifier: GPL-3.0-only
#include "core/project/store.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <thread>

#include "core/project/format.hpp"
#include "platform/windows/files.hpp"
#include "tests/check.hpp"

using namespace librestory;
namespace fs = std::filesystem;

namespace {

struct Stop {};

// Real files that stop the process or run out of space at one chosen step.
class FaultyFiles : public WindowsFiles {
public:
    int stopAt = -1;
    int failAt = -1;
    int steps = 0;

    bool write(const fs::path& path, std::string_view data) override {
        return step([&] { return WindowsFiles::write(path, data); },
                    [&] { (void)WindowsFiles::write(path, data.substr(0, data.size() / 2)); });
    }
    bool writeAt(const fs::path& path, std::uint64_t offset, std::string_view data) override {
        return step([&] { return WindowsFiles::writeAt(path, offset, data); },
                    [&] { (void)WindowsFiles::writeAt(path, offset, data.substr(0, data.size() / 2)); });
    }
    bool replace(const fs::path& from, const fs::path& to) override {
        return step([&] { return WindowsFiles::replace(from, to); }, [] {});
    }
    bool remove(const fs::path& path) override {
        return step([&] { return WindowsFiles::remove(path); }, [] {});
    }

private:
    bool step(const std::function<bool()>& complete, const std::function<void()>& partial) {
        const int index = steps++;
        if (index != stopAt && index != failAt) return complete();
        partial();
        if (index == stopAt) throw Stop{};
        return false;
    }
};

const fs::path root = fs::temp_directory_path() / ("librestory-store-" + std::to_string(std::hash<std::string>{}(fs::current_path().string())));

fs::path folder(const std::string& name) {
    const auto path = root / name;
    fs::remove_all(path);
    fs::create_directories(path);
    return path;
}

Session sample() {
    Session session = *Session::create({30000, 1001}, 48000);
    const AssetId asset = *session.addAsset({Rational(-1, 3), Rational{100}});
    const TrackId video = session.addTrack(TrackKind::Video);
    const TrackId audio = session.addTrack(TrackKind::Audio);
    std::vector<InsertClip> inserts;
    for (std::int64_t i = 0; i < 4; ++i) {
        const Clip clip{{}, session.newLink(), asset, {i * 50, i * 50 + 40}, Rational(i, 7), Rational(3, 2), i == 2};
        inserts.push_back({video, clip});
        if (i == 1) inserts.back().clip.placement = {Rational(1, 3), Rational(-1, 4), Rational(1, 2), Rational(1, 9), {}, Rational(2, 9), {}, Rational(3, 5)};
        inserts.push_back({audio, clip});
        if (i == 2) inserts.back().clip.levels = {Rational(2, 3), 7, 11};
        if (i == 3) inserts.back().clip.levels = {Rational{1}, 0, 5, 9};
    }
    CHECK(session.apply(session.revision(), inserts));
    return session;
}

struct Run {
    std::map<std::uint64_t, std::uint64_t> digests; // every revision the session reached
    std::uint64_t acknowledged = 0;                 // last revision reported as durable
    Session session = sample();
};

// Fourteen edits. Every fourth one is stored by a new generation, not by the journal.
void edit(Run& run, const std::shared_ptr<Files>& files, const fs::path& path) {
    Session& session = run.session;
    run.digests[session.revision()] = digest(*session.snapshot());
    auto store = ProjectStore::create(files, path, session);
    if (store) run.acknowledged = store->storedRevision();
    for (std::int64_t i = 0; i < 14 && store; ++i) {
        const auto& clips = session.snapshot()->tracks[0]->clips;
        const Clip clip = i % 3 != 1 ? clips[static_cast<std::size_t>(i) % 4]
                                     : *std::max_element(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) {
                                           return a.frames.end - a.frames.start < b.frames.end - b.frames.start;
                                       });
        Command command = SlipClip{clip.id, Rational(1, 11 + i)};
        if (i % 6 == 2) command = PlaceClip{clip.id, {Rational(i, 100), {}, Rational(1, 1 + i), {}, Rational(1, 5), {}, {}, Rational{1}}, Levels{Rational{1}, 1 + i % 2, 1}};
        if (i % 3 == 1) command = SplitClip{clip.id, clip.frames.start + 3};
        const auto change = i % 5 == 4 ? session.undo(session.revision()) : session.apply(session.revision(), command);
        CHECK(change);
        run.digests[session.revision()] = digest(*session.snapshot());
        auto& writable = const_cast<ProjectStore&>(*store);
        const auto saved = i % 4 == 3 ? writable.save(session) : writable.record(session, *change);
        if (saved) run.acknowledged = *saved;
        else CHECK(saved.error() == Error::WriteFailed);
    }
}

void matches(const ProjectStore::Opened& opened, const Run& run) {
    const auto expected = run.digests.find(opened.session.revision());
    CHECK(expected != run.digests.end());
    CHECK(digest(*opened.session.snapshot()) == expected->second);
    CHECK(opened.store.storedRevision() == opened.session.revision());
}

const auto real = std::make_shared<WindowsFiles>();

void roundTrip() {
    const auto path = folder("round-trip");
    Run run;
    edit(run, real, path);
    const auto opened = ProjectStore::open(real, path);
    CHECK(opened);
    matches(*opened, run);
    CHECK(equal(*opened->session.snapshot(), *run.session.snapshot()));
    CHECK(opened->session.nextId() == run.session.nextId());
    CHECK(!opened->store.readOnly() && !opened->report.tornTail && !opened->report.previousGeneration);
    CHECK(format::manifest(opened->session) == format::manifest(run.session));
    // One writer at a time, and never over an existing project.
    CHECK(ProjectStore::open(real, path).error() == Error::InUse);
    CHECK(ProjectStore::create(real, path, run.session).error() == Error::InUse);
}

int everyStop() {
    Run complete;
    const auto counter = std::make_shared<FaultyFiles>();
    edit(complete, counter, folder("count"));
    for (int step = 0; step < counter->steps; ++step) {
        const auto path = folder("stop");
        const auto files = std::make_shared<FaultyFiles>();
        files->stopAt = step;
        Run run;
        try {
            edit(run, files, path);
            CHECK(!"The stop was not reached");
        } catch (const Stop&) {
        }
        auto opened = ProjectStore::open(real, path);
        if (!opened) {
            // Only a project whose creation never finished may be missing.
            CHECK(run.acknowledged == 0 && opened.error() == Error::NotFound);
            continue;
        }
        matches(*opened, run);
        CHECK(opened->session.revision() >= run.acknowledged && !opened->store.readOnly());
        // Work continues after the recovery, and the result reopens.
        auto recovered = std::move(opened).value();
        const ClipId id = recovered.session.snapshot()->tracks[0]->clips[0].id;
        const auto change = recovered.session.apply(recovered.session.revision(), SlipClip{id, Rational(1, 5)});
        CHECK(change && recovered.store.record(recovered.session, *change));
        const auto expected = digest(*recovered.session.snapshot());
        recovered.store = std::move(ProjectStore::create(real, folder("other"), recovered.session)).value();
        const auto again = ProjectStore::open(real, path);
        CHECK(again && digest(*again->session.snapshot()) == expected);
    }
    return counter->steps;
}

void everyFullDisk(int steps) {
    for (int step = 0; step < steps; ++step) {
        const auto path = folder("full");
        const auto files = std::make_shared<FaultyFiles>();
        files->failAt = step;
        Run run;
        edit(run, files, path);
        const auto opened = ProjectStore::open(real, path);
        if (!opened) {
            CHECK(run.acknowledged == 0 && opened.error() == Error::NotFound);
            continue;
        }
        matches(*opened, run);
        CHECK(opened->session.revision() >= run.acknowledged);
        // Only a failure of the very last write may leave the last edit unsaved.
        CHECK(opened->session.revision() == run.session.revision() || run.acknowledged < run.session.revision());
    }
}

// Damage must be recovered from or reported. It must never change an edit silently.
int everyDamage() {
    const auto path = folder("damage");
    Run run;
    edit(run, real, path);
    const std::uint64_t last = run.session.revision();
    int cases = 0;
    for (const auto& file : real->list(path)) {
        const std::string original = *real->read(file, 1u << 20);
        const bool isMain = file.filename() == "project.json";
        const bool isPrevious = file.filename() == "project.prev.json";
        const auto probe = [&](const std::string& data) {
            std::ofstream(file, std::ios::binary | std::ios::trunc) << data; // no flush needed here
            const auto opened = ProjectStore::open(real, path);
            CHECK(opened);
            matches(*opened, run);
            const auto& report = opened->report;
            // A journal cut exactly after a record looks like a stop before the next write.
            // It opens at that earlier revision, which matches() has verified.
            const bool cleanCut = original.starts_with(data) && (data.empty() || data.back() == '\n');
            if (opened->session.revision() != last) CHECK(report.tornTail || report.damagedJournal || cleanCut);
            if (isMain) CHECK(opened->session.revision() == last && report.previousGeneration && opened->store.readOnly());
            if (isPrevious) CHECK(opened->session.revision() == last && !opened->store.readOnly());
            ++cases;
        };
        const std::size_t stride = isMain || isPrevious ? 11 : 3;
        for (std::size_t end = 0; !isMain && !isPrevious && end != std::string::npos; end = original.find('\n', end + 1))
            probe(original.substr(0, end ? end + 1 : 0));
        for (std::size_t i = 0; i < original.size(); i += stride) {
            std::string data = original;
            data[i] = static_cast<char>(data[i] ^ (1 << (i % 8)));
            probe(data);
            if (i % (stride * 3) == 0) probe(original.substr(0, i));
        }
        CHECK(real->write(file, original));
    }
    // With both generations damaged, the project is refused and left untouched.
    CHECK(real->write(path / "project.json", "{}") && real->write(path / "project.prev.json", ""));
    CHECK(ProjectStore::open(real, path).error() == Error::Damaged);
    CHECK(real->read(path / "project.json", 10) == "{}");
    return cases;
}

std::string sealed(std::string body) {
    char sum[17];
    std::snprintf(sum, sizeof sum, "%016llx", static_cast<unsigned long long>(format::checksum(body)));
    return body + ",\n\"checksum\":\"" + sum + "\"}\n";
}

void refusals() {
    const auto path = folder("newer");
    Run run;
    edit(run, real, path);
    const std::string text = format::manifest(run.session);
    const std::string body = text.substr(0, text.rfind(",\n\"checksum\""));
    CHECK(format::readManifest(sealed(body)));
    // A newer project is never replaced by its older generation.
    std::string newer = body;
    newer.replace(newer.find("\"schema\":31"), 11, "\"schema\":32");
    CHECK(real->write(path / "project.json", sealed(newer)));
    CHECK(ProjectStore::open(real, path).error() == Error::NewerVersion);

    { // Schema 12 had no even level, 14 nothing that goes under, 16 no pitch to keep, 17 no line, 19 no less noise, 20 no tone, and 30 no space.
        Session session = *Session::create({25}, 48000);
        Clip clip{{}, {}, *session.addAsset({Rational{0}, Rational{10}}), {0, 50}, Rational{0}, Rational{1}, false};
        clip.levels.lowCut = 80;
        clip.levels.even = Rational(2, 3);
        clip.levels.usual = Rational(-187, 10);
        clip.levels.under = 12;
        clip.levels.keepPitch = true;
        clip.levels.denoise = 15;
        clip.levels.tone = {-12, 3, 5};
        clip.levels.space = {Room::Hall, 35};
        clip.levels.line = {{Rational{0}, Rational(1, 3)}, {Rational(1, 7), Rational{2}}};
        CHECK(session.apply(session.revision(), std::vector<InsertClip>{{session.addTrack(TrackKind::Audio), clip}}));
        const std::string now = format::manifest(session);
        const auto again = format::readManifest(now);
        CHECK(again && equal(*again->snapshot(), *session.snapshot()) && again->snapshot()->tracks[0]->clips[0].levels == clip.levels);
        std::string twelfth = now.substr(0, now.rfind(",\n\"checksum\""));
        twelfth.replace(twelfth.find("\"schema\":31"), 11, "\"schema\":12");
        const std::string field = ",\"even\":[2,3],\"usual\":[-187,10],\"under\":12,\"keepPitch\":true,\"denoise\":15,\"line\":[{\"at\":[0,1],\"volume\":[1,3]},{\"at\":[1,7],\"volume\":[2,1]}],\"tone\":{\"bass\":-12,\"clarity\":3,\"treble\":5},\"space\":{\"room\":\"hall\",\"amount\":35}";
        CHECK(twelfth.find(field) != std::string::npos);
        twelfth.erase(twelfth.find(field), field.size());
        const auto old = format::readManifest(sealed(twelfth));
        Levels before;
        before.lowCut = 80;
        CHECK(old && old->snapshot()->tracks[0]->clips[0].levels == before && digest(*old->snapshot()) != digest(*session.snapshot()));
    }

    { // Schema 11 had no low cut.
        Session session = *Session::create({25}, 48000);
        Clip clip{{}, {}, *session.addAsset({Rational{0}, Rational{10}}), {0, 50}, Rational{0}, Rational{1}, false};
        clip.levels.volume = Rational{2};
        clip.levels.lowCut = 80;
        CHECK(session.apply(session.revision(), std::vector<InsertClip>{{session.addTrack(TrackKind::Audio), clip}}));
        const std::string now = format::manifest(session);
        const auto again = format::readManifest(now);
        CHECK(again && equal(*again->snapshot(), *session.snapshot()) && again->snapshot()->tracks[0]->clips[0].levels == clip.levels);
        std::string eleventh = now.substr(0, now.rfind(",\n\"checksum\""));
        eleventh.replace(eleventh.find("\"schema\":31"), 11, "\"schema\":11");
        const std::string field = ",\"lowCut\":80,\"even\":[0,1],\"usual\":[0,1],\"under\":0,\"keepPitch\":false,\"denoise\":0";
        CHECK(eleventh.find(field) != std::string::npos);
        eleventh.erase(eleventh.find(field), field.size());
        const auto old = format::readManifest(sealed(eleventh));
        CHECK(old && old->snapshot()->tracks[0]->clips[0].levels == Levels{Rational{2}} && digest(*old->snapshot()) != digest(*session.snapshot()));
    }

    { // Schema 10 had no path. The same project without one is the same file.
        std::string tenth = body;
        tenth.replace(tenth.find("\"schema\":31"), 11, "\"schema\":10");
        const auto read = format::readManifest(sealed(tenth));
        CHECK(body.find("path") == std::string::npos && read && digest(*read->snapshot()) == digest(*run.session.snapshot()) && !format::isCurrent(tenth));
        Session moving = *Session::create({25}, 48000);
        Clip clip{{}, {}, *moving.addAsset({Rational{-10}, Rational{10}}), {0, 50}, Rational{0}, Rational{1}, false};
        Placement aside;
        aside.x = Rational(1, 3);
        clip.cover = {Rational(1, 3), Rational(2, 7), Rational(1, 20)};
        clip.path = {{Rational(-1, 7), {}, Rational(1, 3), Rational(2, 7)}, {Rational(3, 7), aside, Rational(1, 9), Rational{2}}};
        const TrackId track = moving.addTrack(TrackKind::Video);
        const auto added = moving.apply(moving.revision(), std::vector<InsertClip>{{track, clip}});
        const std::string now = format::manifest(moving);
        const auto again = format::readManifest(now);
        CHECK(added && again && equal(*again->snapshot(), *moving.snapshot()) && again->snapshot()->tracks[0]->clips[0].path == clip.path);
        CHECK(now.find("smooth") == std::string::npos && moving.apply(moving.revision(), SmoothClip{added->clips[0].after->id}));
        const std::string smooth = format::manifest(moving);
        const auto gentle = format::readManifest(smooth);
        CHECK(gentle && equal(*gentle->snapshot(), *moving.snapshot()) && gentle->snapshot()->tracks[0]->clips[0].smooth);
        CHECK(digest(*gentle->snapshot()) != digest(*again->snapshot()));
        // Colors belong to a file, not to a cover.
        clip.cover = {};
        clip.path.clear();
        clip.frames = {50, 100};
        clip.ramp = Rational(-1, 7000);
        clip.grade = {Rational(1, 7), Rational(-2, 7), Rational{1}, Rational{-1}, Rational(1, 3), Rational(1, 4), Rational(3, 7), Rational(-1, 9)};
        clip.grade.curves = {{{{Rational{0}, Rational(1, 9)}, {Rational(1, 2), Rational(2, 3)}, {Rational{1}, Rational{1}}}, {}, {}, {{Rational(1, 8), Rational{0}}, {Rational(7, 8), Rational{1}}}}};
        CHECK(now.find("grade") == std::string::npos && moving.apply(moving.revision(), std::vector<InsertClip>{{track, clip}}));
        const auto colored = format::readManifest(format::manifest(moving));
        CHECK(colored && equal(*colored->snapshot(), *moving.snapshot()) && colored->snapshot()->tracks[0]->clips[1].grade == clip.grade);
        CHECK(now.find("ramp") == std::string::npos && colored->snapshot()->tracks[0]->clips[1].ramp == clip.ramp && digest(*colored->snapshot()) == digest(*moving.snapshot()));
        // How a picture meets what is below has a name, and an unknown one is damage.
        CHECK(now.find("blend") == std::string::npos);
        const ClipId top = moving.snapshot()->tracks[0]->clips[1].id;
        for (const Blend blend : {Blend::Screen, Blend::Add, Blend::Multiply, Blend::Overlay}) {
            CHECK(moving.apply(moving.revision(), SetBlend{{top}, blend}));
            const auto kept = format::readManifest(format::manifest(moving));
            CHECK(kept && equal(*kept->snapshot(), *moving.snapshot()) && kept->snapshot()->tracks[0]->clips[1].blend == blend);
        }
        std::string odd = format::manifest(moving);
        odd = odd.substr(0, odd.rfind(",\n\"checksum\""));
        CHECK(odd.find("\"overlay\"") != std::string::npos && format::readManifest(sealed(odd)));
        odd.replace(odd.find("\"overlay\""), 9, "\"overlap\"");
        CHECK(!format::readManifest(sealed(odd)));
        // A turn and a mirror are only written if there are any.
        CHECK(now.find("turn") == std::string::npos && now.find("mirrored") == std::string::npos);
        {
            Placement tilted;
            tilted.turn = Rational(-451, 10);
            CHECK(moving.apply(moving.revision(), PlaceClip{top, tilted}) && moving.apply(moving.revision(), MirrorClips{{top}, true}));
            const auto kept = format::readManifest(format::manifest(moving));
            CHECK(kept && equal(*kept->snapshot(), *moving.snapshot()) && kept->snapshot()->tracks[0]->clips[1].placement == tilted && kept->snapshot()->tracks[0]->clips[1].mirrored);
            for (int i = 0; i < 2; ++i) CHECK(moving.undo(moving.revision()));
        }
        CHECK(now.find("edge") == std::string::npos);
        {
            const Edge edge{Rational(3, 4), Rational(1, 100), 0x65c7ff};
            CHECK(moving.apply(moving.revision(), SetEdge{{top}, edge}));
            const auto kept = format::readManifest(format::manifest(moving));
            CHECK(kept && equal(*kept->snapshot(), *moving.snapshot()) && kept->snapshot()->tracks[0]->clips[1].edge == edge && moving.undo(moving.revision()));
        }
        // So has a transition.
        CHECK(now.find("crossing") == std::string::npos);
        for (int i = 1; i <= static_cast<int>(Crossing::PushUp); ++i) {
            CHECK(moving.apply(moving.revision(), SetCrossing{top, static_cast<Crossing>(i)}));
            const auto kept = format::readManifest(format::manifest(moving));
            CHECK(kept && equal(*kept->snapshot(), *moving.snapshot()) && kept->snapshot()->tracks[0]->clips[1].crossing == static_cast<Crossing>(i));
        }
        std::string strange = format::manifest(moving);
        strange = strange.substr(0, strange.rfind(",\n\"checksum\""));
        CHECK(strange.find("\"push-up\"") != std::string::npos && format::readManifest(sealed(strange)));
        strange.replace(strange.find("\"push-up\""), 9, "\"push-in\"");
        CHECK(!format::readManifest(sealed(strange)));
        CHECK(moving.apply(moving.revision(), SetCrossing{top, Crossing::Mix}));
        // A look has the name of its file, and never a way to another folder.
        CHECK(now.find("look") == std::string::npos);
        CHECK(moving.apply(moving.revision(), SetLook{{top}, {"Caf\xc3\xa9.cube", Rational(2, 3)}}));
        std::string dressed = format::manifest(moving);
        const auto worn = format::readManifest(dressed);
        CHECK(worn && equal(*worn->snapshot(), *moving.snapshot()) && worn->snapshot()->tracks[0]->clips[1].look == (Look{"Caf\xc3\xa9.cube", Rational(2, 3)}));
        dressed = dressed.substr(0, dressed.rfind(",\n\"checksum\""));
        dressed.replace(dressed.find("Caf\xc3\xa9.cube"), 10, "../../cube");
        CHECK(!format::readManifest(sealed(dressed)));
        // Points out of order, or a first one that differs from the clip, are damage.
        const std::string inside = now.substr(0, now.rfind(",\n\"checksum\""));
        for (const auto& [good, bad] : {std::pair{"\"at\":[3,7]", "\"at\":[-3,7]"}, {"\"at\":[-1,7],\"width\":[1,3]", "\"at\":[-1,7],\"width\":[1,4]"}, {"\"path\":[", "\"path\":[7,"}}) {
            std::string wrong = inside;
            CHECK(wrong.find(good) != std::string::npos);
            wrong.replace(wrong.find(good), std::string(good).size(), bad);
            CHECK(!format::readManifest(sealed(wrong)));
        }
        CHECK(format::readManifest(sealed(inside)));
    }

    { // Schema 9 had no balance.
        Session session = *Session::create({25}, 48000);
        Clip clip{{}, {}, *session.addAsset({Rational{-10}, Rational{10}}), {0, 50}, Rational{0}, Rational{1}, false};
        clip.levels = {Rational(1, 2), 0, 0, 0, Rational(-2, 7)};
        CHECK(session.apply(session.revision(), std::vector<InsertClip>{{session.addTrack(TrackKind::Audio), clip}}));
        const std::string now = format::manifest(session);
        const auto again = format::readManifest(now);
        CHECK(again && equal(*again->snapshot(), *session.snapshot()) && again->snapshot()->tracks[0]->clips[0].levels == clip.levels);
        std::string ninth = now.substr(0, now.rfind(",\n\"checksum\""));
        ninth.replace(ninth.find("\"schema\":31"), 11, "\"schema\":9");
        const std::string field = ",\"balance\":[-2,7]";
        CHECK(ninth.find(field) != std::string::npos);
        ninth.erase(ninth.find(field), field.size());
        const auto old = format::readManifest(sealed(ninth));
        CHECK(old && old->snapshot()->tracks[0]->clips[0].levels == (Levels{Rational(1, 2), 0, 0}) && digest(*old->snapshot()) != digest(*session.snapshot()));
    }

    { // Schema 8 had no covers.
        std::string eighth = body;
        eighth.replace(eighth.find("\"schema\":31"), 11, "\"schema\":8");
        const auto read = format::readManifest(sealed(eighth));
        CHECK(body.find("cover") == std::string::npos && read && digest(*read->snapshot()) == digest(*run.session.snapshot()) && !format::isCurrent(eighth));
        Session hidden = *Session::create({25}, 48000);
        Clip clip{{}, {}, *hidden.addAsset({Rational{-10}, Rational{10}}), {0, 50}, Rational{0}, Rational{1}, false};
        clip.cover = {Rational(1, 3), Rational(2, 7), Rational(1, 20)};
        const auto added = hidden.apply(hidden.revision(), std::vector<InsertClip>{{hidden.addTrack(TrackKind::Video), clip}});
        const auto again = format::readManifest(format::manifest(hidden));
        CHECK(added && again && equal(*again->snapshot(), *hidden.snapshot()) && again->snapshot()->tracks[0]->clips[0].cover == clip.cover);
    }

    { // Schema 7 had no markers. An edit without any has no field for them.
        std::string seventh = body;
        seventh.replace(seventh.find("\"schema\":31"), 11, "\"schema\":7");
        const auto read = format::readManifest(sealed(seventh));
        CHECK(body.find("markers") == std::string::npos && read && digest(*read->snapshot()) == digest(*run.session.snapshot()) && !format::isCurrent(seventh));
        Session marked = run.session;
        CHECK(marked.setMarker(12, "\"\xc3\xa9\"\n]") && marked.setMarker(0, ""));
        const auto again = format::readManifest(format::manifest(marked));
        CHECK(again && equal(*again->snapshot(), *marked.snapshot()) && again->snapshot()->markers.size() == 2 && !equal(*again->snapshot(), *run.session.snapshot()));
        CHECK(digest(*again->snapshot()) == digest(*marked.snapshot()) && digest(*marked.snapshot()) != digest(*run.session.snapshot()));
        for (const char* list : {"[[-1,\"\"]]", "[[1,\"a\"],[1,\"b\"]]", "[[1]]", "[1]"})
            CHECK(!format::readManifest(sealed(body + ",\n\"markers\":" + list)));
        CHECK(format::readManifest(sealed(body + ",\n\"markers\":[[1,\"a\"],[2,\"b\"]]")));
    }

    { // Schema 6 had no text. The same project without one is the same file.
        std::string sixth = body;
        sixth.replace(sixth.find("\"schema\":31"), 11, "\"schema\":6");
        const auto read = format::readManifest(sealed(sixth));
        CHECK(read && digest(*read->snapshot()) == digest(*run.session.snapshot()) && !format::isCurrent(sixth));
        Session words = *Session::create({25}, 48000);
        const AssetId any = *words.addAsset({Rational{-10}, Rational{10}});
        Clip clip{{}, {}, any, {0, 50}, Rational{0}, Rational{1}, false};
        clip.text = {"L'\xc3\xa9t\xc3\xa9 \"2026\"\n\\o/", Rational(1, 7), 0x12abff, true};
        const auto added = words.apply(words.revision(), std::vector<InsertClip>{{words.addTrack(TrackKind::Video), clip}});
        CHECK(added);
        const auto again = format::readManifest(format::manifest(words));
        CHECK(again && equal(*again->snapshot(), *words.snapshot()) && again->snapshot()->tracks[0]->clips[0].text == clip.text);
        CHECK(digest(*again->snapshot()) == digest(*words.snapshot()));
        const auto line = format::readRecord(format::record({words.revision(), words.nextId(), added->clips}));
        CHECK(line && line->changes.size() == 1 && line->changes[0].after == added->clips[0].after);
    }

    { // Schema 23 had texts without font, bold and outline.
        Session words = *Session::create({25}, 48000);
        Clip clip{{}, {}, *words.addAsset({Rational{-10}, Rational{10}}), {0, 50}, Rational{0}, Rational{1}, false};
        clip.text = {"words", Rational(1, 7), 0x12abff, true, "Caf\xc3\xa9 \"Sans\"", true, Rational(3, 25), 0x10203};
        CHECK(words.apply(words.revision(), std::vector<InsertClip>{{words.addTrack(TrackKind::Video), clip}}));
        const std::string now = format::manifest(words);
        const auto again = format::readManifest(now);
        CHECK(again && again->snapshot()->tracks[0]->clips[0].text == clip.text && digest(*again->snapshot()) == digest(*words.snapshot()));
        std::string former = now.substr(0, now.rfind(",\n\"checksum\""));
        former.replace(former.find("\"schema\":31"), 11, "\"schema\":23");
        const std::string field = ",\"font\":\"Caf\xc3\xa9 \\\"Sans\\\"\",\"bold\":true,\"outline\":[3,25],\"outlineColor\":66051";
        CHECK(former.find(field) != std::string::npos);
        former.erase(former.find(field), field.size());
        const auto old = format::readManifest(sealed(former));
        CHECK(old && !format::isCurrent(former) && old->snapshot()->tracks[0]->clips[0].text == (Text{"words", Rational(1, 7), 0x12abff, true}));
    }

    { // Schema 5 had tracks without mute and solo.
        std::string fifth = body;
        fifth.replace(fifth.find("\"schema\":31"), 11, "\"schema\":5");
        const std::string field = ",\"muted\":false,\"solo\":false";
        CHECK(fifth.find(field) != std::string::npos);
        for (auto at = fifth.find(field); at != std::string::npos; at = fifth.find(field)) fifth.erase(at, field.size());
        const auto read = format::readManifest(sealed(fifth));
        CHECK(read && digest(*read->snapshot()) == digest(*run.session.snapshot()) && !format::isCurrent(fifth));
        Session states = run.session;
        CHECK(states.setState(states.snapshot()->tracks[0]->id, {.locked = true, .solo = true}));
        CHECK(states.setState(states.snapshot()->tracks[1]->id, {.muted = true}));
        const auto again = format::readManifest(format::manifest(states));
        CHECK(again && equal(*again->snapshot(), *states.snapshot()));
        CHECK(again->snapshot()->tracks[0]->state == (TrackState{true, false, true}) && again->snapshot()->tracks[1]->state == (TrackState{false, true, false}));
    }

    { // Schema 4 had levels without a crossfade.
        std::string fourth = body;
        fourth.replace(fourth.find("\"schema\":31"), 11, "\"schema\":4");
        const std::string field = ",\"crossfade\":0";
        CHECK(fourth.find(field) != std::string::npos);
        for (auto at = fourth.find(field); at != std::string::npos; at = fourth.find(field)) fourth.erase(at, field.size());
        const auto read = format::readManifest(sealed(fourth));
        CHECK(read && digest(*read->snapshot()) == digest(*run.session.snapshot()) && !format::isCurrent(fourth));
    }

    // Schema 2 had no canvas and no placement.
    Session plain = sample();
    const auto placed = plain.snapshot(); // keeps the clips alive during the edits
    for (const auto& clip : placed->tracks[0]->clips)
        CHECK(plain.apply(plain.revision(), PlaceClip{clip.id, {}}));
    for (const auto& clip : placed->tracks[1]->clips)
        CHECK(plain.apply(plain.revision(), PlaceClip{clip.id, {}, Levels{}}));
    std::string older = format::manifest(plain);
    older.erase(older.rfind(",\n\"checksum\""));
    CHECK(older.find("levels") == std::string::npos);
    { // Schema 3 had no levels.
        std::string third = older;
        third.replace(third.find("\"schema\":31"), 11, "\"schema\":3");
        const auto read = format::readManifest(sealed(third));
        CHECK(read && digest(*read->snapshot()) == digest(*plain.snapshot()) && !format::isCurrent(third));
    }
    CHECK(older.find("placement") == std::string::npos);
    older.replace(older.find("\"schema\":31"), 11, "\"schema\":2");
    const std::string canvas = ",\n\"canvas\":[1920,1080]";
    CHECK(older.find(canvas) != std::string::npos);
    older.erase(older.find(canvas), canvas.size());
    const auto second = format::readManifest(sealed(older));
    CHECK(second && digest(*second->snapshot()) == digest(*plain.snapshot()));
    // The first edit writes a new manifest. In the journal of the old one, an
    // older version would read it and drop the placement without a word.
    {
        const auto old = folder("schema-2");
        CHECK(real->write(old / "project.json", sealed(older)));
        auto opened = std::move(ProjectStore::open(real, old)).value();
        Placement half;
        half.scale = Rational(1, 2);
        const auto change = opened.session.apply(opened.session.revision(),
                                                 PlaceClip{plain.snapshot()->tracks[0]->clips[0].id, half});
        CHECK(change && opened.store.record(opened.session, *change));
        CHECK(real->read(old / "project.json", 1u << 20)->starts_with("{\"schema\":31,"));
        const auto next = opened.session.undo(opened.session.revision());
        const std::string kept = *real->read(old / "project.json", 1u << 20);
        CHECK(next && opened.store.record(opened.session, *next)); // the journal again
        CHECK(real->read(old / "project.json", 1u << 20) == kept);
    }

    // Schema 1 had no media files either.
    older.replace(older.find("\"schema\":2"), 10, "\"schema\":1");
    const std::string media = ",\"file\":\"\",\"stream\":0";
    CHECK(older.find(media) != std::string::npos);
    older.erase(older.find(media), media.size());
    const auto migrated = format::readManifest(sealed(older));
    CHECK(migrated && digest(*migrated->snapshot()) == digest(*plain.snapshot()));

    // Any text survives as a file name.
    Session named = *Session::create({25}, 48000);
    std::string name = "a\"b\\c/\xc3\xa9";
    for (char c = 1; c < 0x20; ++c) name += c;
    CHECK(named.addAsset({Rational{0}, Rational{1}, name, 3}));
    const auto read = format::readManifest(format::manifest(named));
    CHECK(read && read->snapshot()->assets.begin()->second.file == name && read->snapshot()->assets.begin()->second.stream == 3);

    // Well-formed files that describe an impossible edit are refused as well.
    const auto broken = [&](const std::string& from, const std::string& to) {
        std::string changed = body;
        CHECK(changed.find(from) != std::string::npos);
        changed.replace(changed.find(from), from.size(), to);
        CHECK(!format::readManifest(sealed(changed)));
    };
    broken("\"nextId\":", "\"nextId\":1,\"x\":");
    broken("\"rate\":[30000,1001]", "\"rate\":[30000,0]");
    broken("\"sampleRate\":48000", "\"sampleRate\":48000.5");
    broken("\"canvas\":[1920,1080]", "\"canvas\":[1921,1080]");
    broken("\"canvas\":[1920,1080]", "\"canvas\":[1920]");
    broken("\"scale\":[1,3]", "\"scale\":[0,1]");
    broken("\"kind\":\"video\"", "\"kind\":\"other\"");
    broken("\"start\":0,", "\"start\":-1,");
    broken("\"start\":50,", "\"start\":1,");
    broken("\"asset\":1", "\"asset\":2");
    broken("\"file\":\"", "\"file\":\"\\q");
    broken("\"file\":\"", "\"file\":\"\\u0041");
    broken("\"stream\":0", "\"stream\":-1");
    broken("\"assets\":", "\"revision\":1,\"assets\":");
    broken("\"assets\":[", "\"assets\":" + std::string(100000, '['));
    CHECK(format::checksum("123456789") == 0x995dc9bbdf1939fa); // published CRC-64/XZ check value
}

// Virus scanners and search indexes open new files for a moment.
void waitsForOtherPrograms() {
    const auto from = root / "busy.tmp", to = root / "busy.json";
    fs::create_directories(root);
    const auto hold = [](const fs::path& path) { return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); };
    const auto during = [](HANDLE held, const auto& work) {
        CHECK(held != INVALID_HANDLE_VALUE);
        std::jthread later([held] {
            std::this_thread::sleep_for(std::chrono::milliseconds{100});
            CloseHandle(held);
        });
        return work();
    };
    CHECK(real->write(from, "one") && real->write(to, "old"));
    CHECK(during(hold(from), [&] { return real->replace(from, to); }) && real->read(to, 10) == "one");
    CHECK(real->write(from, "two") && during(hold(to), [&] { return real->replace(from, to); }) && real->read(to, 10) == "two");
    CHECK(during(hold(to), [&] { return real->write(to, "three"); }) && real->read(to, 10) == "three");
    CHECK(during(hold(to), [&] { return real->writeAt(to, 5, "!"); }) && real->read(to, 10) == "three!");
    // But not for ever, and a second window learns at once that the project is in use.
    const HANDLE kept = hold(to);
    auto start = std::chrono::steady_clock::now();
    CHECK(real->write(from, "four") && !real->replace(from, to) && std::chrono::steady_clock::now() - start < std::chrono::seconds{3});
    CloseHandle(kept);
    CHECK(real->read(to, 10) == "three!");
    const auto lock = real->lock(root / "busy.lock");
    start = std::chrono::steady_clock::now();
    CHECK(lock && !real->lock(root / "busy.lock") && std::chrono::steady_clock::now() - start < std::chrono::milliseconds{200});
}

} // namespace

int main() {
    roundTrip();
    const int steps = everyStop();
    everyFullDisk(steps);
    const int cases = everyDamage();
    refusals();
    waitsForOtherPrograms();
    fs::remove_all(root);
    std::printf("%d stops, %d full disks, %d damaged files\n", steps, steps, cases);
}
