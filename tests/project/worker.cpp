// SPDX-License-Identifier: GPL-3.0-only
// Edits a project until it is killed, or prints the recovered state.
#include <cstdio>
#include <cstring>

#include "core/project/format.hpp"
#include "core/project/store.hpp"
#include "platform/windows/files.hpp"

using namespace librestory;

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const auto files = std::make_shared<WindowsFiles>();
    if (!files->exists(std::filesystem::path(argv[2]) / "project.json") && std::strcmp(argv[1], "create") == 0) {
        Session session = *Session::create({30000, 1001}, 48000);
        const AssetId asset = *session.addAsset({Rational{0}, Rational{1000000}});
        const TrackId track = session.addTrack(TrackKind::Video);
        std::vector<InsertClip> inserts;
        for (std::int64_t i = 0; i < 2000; ++i)
            inserts.push_back({track, {{}, {}, asset, {i * 10, i * 10 + 10}, Rational{i}, Rational{1}, false}});
        if (!session.apply(session.revision(), inserts)) return 3;
        return ProjectStore::create(files, argv[2], session) ? 0 : 4;
    }
    auto result = ProjectStore::open(files, argv[2]);
    if (!result) {
        std::fprintf(stderr, "%s\n", name(result.error()).data());
        return 5;
    }
    auto opened = std::move(result).value();
    if (std::strcmp(argv[1], "show") == 0) {
        std::printf("%llu %d\n%s", static_cast<unsigned long long>(opened.session.revision()), opened.store.readOnly(),
                    format::manifest(opened.session).c_str());
        return 0;
    }
    for (std::size_t i = 0;; ++i) {
        const ClipId id = opened.session.snapshot()->tracks[0]->clips[i * 137 % 2000].id;
        const auto change = opened.session.apply(opened.session.revision(), SlipClip{id, Rational(1, 7)});
        if (!change) return 6;
        const auto saved = i % 20 == 19 ? opened.store.save(opened.session) : opened.store.record(opened.session, *change);
        if (!saved) return 7;
        std::printf("%llu\n", static_cast<unsigned long long>(*saved));
        std::fflush(stdout);
    }
}
