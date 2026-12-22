// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "gpu.hpp"
#include <map>

// Everything that changes the pixels of a reduced tile. Playback speed and
// direction only choose which source picture is requested.
struct TileKey {
    int source=0,frame=0;
    std::array<int,4> crop{0,0,3840,2160};
    int width=960;
    bool grade=false;
    unsigned generation=0;          // device lifetime
    auto operator<=>(const TileKey&) const=default;
};

// A hard bound on every tile texture this cache ever allocates, including the
// ones a caller still leases. Entries leave in least recently used order. A
// texture is written again only when the last outside lease is gone. All writes
// and reads use one immediate context, so command order protects pending work.
struct TileCache {
    struct Entry { Surface image; uint64_t used; };
    std::map<TileKey,Entry> entries;
    std::vector<Surface> images;
    size_t limit,bytes=0,peak=0;
    uint64_t clock=0;
    int hits=0,misses=0,evicted=0;
    explicit TileCache(size_t bound) : limit(bound) {}
    static size_t cost(int width) { return size_t(width)*(width*9/16)*4; }

    Surface find(const TileKey& key) {
        auto it=entries.find(key);
        if (it==entries.end()) { ++misses; return {}; }
        ++hits;
        it->second.used=++clock;
        return it->second.image;
    }
    void store(const TileKey& key,Surface image) { entries[key]={std::move(image),++clock}; }
    bool evict() {
        auto oldest=entries.end();
        for (auto it=entries.begin();it!=entries.end();++it)
            if (it->second.image.use_count()==2 &&
                (oldest==entries.end() || it->second.used<oldest->second.used)) oldest=it;
        if (oldest==entries.end()) return false;
        entries.erase(oldest);
        ++evicted;
        return true;
    }
    Surface take(Device& device,int width) {
        for (;;) {
            for (auto& item:images) if (item.use_count()==1 && item->width==width) return item;
            if (bytes+cost(width)<=limit) {
                images.push_back(std::make_shared<GpuImage>(device,width));
                bytes+=cost(width);
                peak=std::max(peak,bytes);
                return images.back();
            }
            auto idle=std::find_if(images.begin(),images.end(),[](auto& i){return i.use_count()==1;});
            if (idle!=images.end()) {
                bytes-=cost((*idle)->width);
                images.erase(idle);
            } else if (!evict()) throw std::runtime_error("Every tile is leased");
        }
    }
};
