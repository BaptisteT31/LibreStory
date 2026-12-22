// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QCoreApplication>
#include <QSize>
#include <atomic>
#include <functional>
#include <list>
#include <map>
#include <tuple>

#include "apps/desktop/media_service.hpp"
#include "core/plan/plan.hpp"
#include "core/runtime/lease_cache.hpp"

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
    };
    using Targets = std::vector<Target>; // top to bottom
    using Shared = std::shared_ptr<const Image>;
    struct Layers {
        std::vector<std::pair<Shared, Placement>> pictures; // top to bottom
        QString problem;                                    // why others are missing, or nothing
    };

    // What a frame needs on a canvas of this size. The plan must contain it.
    static Targets targets(const Sequence&, const Plan&, std::int64_t frame, QSize size,
                           const std::function<std::filesystem::path(const Asset&)>& mediaPath);
    static std::int64_t bytes(QSize);
    // Only the layers that can be seen. Later calls are faster, thanks to a cache.
    Layers visible(const Targets&, QSize, std::stop_token);
    // Nothing without a picture.
    static std::optional<Image> draw(const Layers&, QSize);
    // Closes all files.
    void clear();

private:
    struct Source {
        std::filesystem::path file;
        int stream;
        RemoteVideo reader;
        std::uint64_t number; // tells apart two openings of one file
        std::size_t last = 0; // picture of the previous request
    };
    // One for each track: tracks decode at the same time, and two of them can use
    // different times of one file.
    struct Lane {
        MediaProcess media{mediaServices()};
        std::list<Source> sources; // most recent first
    };
    using Key = std::tuple<std::uint64_t, std::size_t, int, int>; // opening, picture, box

    // Runs on several threads, each with its own lane.
    std::pair<Shared, QString> decode(Lane&, const Target&, std::stop_token);

    std::map<TrackId, Lane> lanes_;
    std::map<std::tuple<std::filesystem::path, int, int, int>, QSize> sizes_; // of a picture, by file, stream and box
    std::atomic<std::uint64_t> openings_ = 0;
    LeaseCache<Key, Shared> images_{cacheBytes};
};

} // namespace librestory
