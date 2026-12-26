// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QCoreApplication>
#include <QSize>
#include <atomic>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>

#include "apps/desktop/media_service.hpp"
#include "core/plan/plan.hpp"
#include "core/runtime/lease_cache.hpp"
#include "engine/video/compose.hpp"
#include "engine/video/cube.hpp"

namespace librestory {

// Decodes and composes the pictures of a sequence, for the preview and for an
// export. One renderer serves one thread at a time.
class Renderer {
    Q_DECLARE_TR_FUNCTIONS(Renderer)

public:
    static constexpr std::size_t cacheBytes = 256u << 20;
    struct Target {
        TrackId track;
        std::filesystem::path file; // empty if the clip has no usable file
        QString problem;            // the reason
        int stream = 0;
        Rational time;
        Placement placement;
        QSize box; // largest size at which the whole picture is needed
        ClipId clip;
        ClipId partner = {}; // the other clip of a crossfade
        double share = 1;    // of this clip in the crossfade
        bool entering = false;
        bool side = false; // see Layer
        Text text = {};    // instead of a file
        Cover cover = {};  // the same
        Grade grade = {};  // of a file
        Blend blend = Blend::Normal;
        Drawing::Wipe wipe = {}; // see Drawing
        bool mirrored = false;
        Edge edge = {};
        std::filesystem::path look = {}; // of a file, empty for none
        double strength = 0;             // of the look
        bool drawn() const { return cover || !text.content.empty(); }
        bool empty() const { return file.empty() && !drawn(); }
    };
    using Targets = std::vector<Target>; // top to bottom
    using Shared = std::shared_ptr<const Image>;
    struct Layers {
        struct Picture {
            Shared image;
            Placement placement;
            Rational share{1}; // see Drawing
            ClipId clip = {};
            Cover cover = {}; // instead of the image
            Blend blend = Blend::Normal;
            Drawing::Wipe wipe = {};
            bool mirrored = false;
            Edge edge = {};
        };
        std::vector<Picture> pictures; // top to bottom
        QString problem;               // why others are missing, or nothing
    };

    // What a frame needs on a canvas of this size. The plan must contain it. Looks are
    // files in a folder of their own.
    static Targets targets(const Sequence&, const Plan&, std::int64_t frame, QSize size,
                           const std::function<std::filesystem::path(const Asset&)>& mediaPath, const std::filesystem::path& looks);
    static std::int64_t bytes(QSize);
    // Only the layers that can be seen. Later calls are faster, thanks to a cache.
    Layers visible(const Targets&, QSize, std::stop_token);
    // Opens and decodes a picture that is needed soon, without waiting for it. Only
    // for a lane that nothing uses until then.
    void prepare(const Target&, std::stop_token);
    // Null without a picture.
    static Shared draw(const Layers&, QSize);
    // Closes all files.
    void clear();

    // The words of a target on a canvas of their own.
    Shared write(const Target&);

private:
    struct Source {
        std::filesystem::path file;
        int stream;
        RemoteVideo reader;
        std::uint64_t number; // tells apart two openings of one file
        std::size_t last = 0; // picture of the previous request
    };
    // One for each track, and a second one for crossfades: they decode at the same
    // time, and two of them can use different times of one file.
    struct Lane {
        MediaProcess media{mediaServices()};
        std::list<Source> sources; // most recent first
        std::mutex mutex;          // prepare() works beside the others
        ClipId prepared;
        std::future<void> preparing; // last, so that it ends first
    };
    using Key = std::tuple<std::uint64_t, std::size_t, int, int>; // opening, picture, box

    // Runs on several threads, usually each with its own lane.
    // With the colors of the clip. Without its look if that cannot be read, and then with a problem.
    std::pair<Shared, QString> read(Lane&, const Target&, const Cube*, std::size_t sources, std::stop_token);
    std::pair<Shared, QString> decode(Lane&, const Target&, std::size_t sources, std::stop_token);
    std::size_t sourcesPerLane() const;

    std::map<std::pair<TrackId, bool>, Lane> lanes_;
    struct Known {
        QSize size;
        bool transparent = false;
    };
    std::map<std::tuple<std::filesystem::path, int, int, int>, Known> known_; // of a picture, by file, stream and box
    std::map<std::filesystem::path, std::optional<Cube>> looks_; // nothing if it could not be read the last time
    std::atomic<std::uint64_t> openings_ = 0;
    LeaseCache<Key, Shared> images_{cacheBytes};
    struct Written {
        Text text;
        QSize box;
        Shared image;
    };
    std::list<Written> written_; // most recent first
};

} // namespace librestory
