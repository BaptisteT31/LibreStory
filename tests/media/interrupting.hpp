// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stop_token>
#include <vector>

#include "engine/media/media.hpp"

namespace librestory {

// Cancels a request in the middle of one of its reads, at each read in turn. The
// next request must not notice.
class Interrupting : public ByteSource {
public:
    explicit Interrupting(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        bytes_.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::int64_t size() override { return static_cast<std::int64_t>(bytes_.size()); }
    int read(std::int64_t position, void* data, int size) override {
        if (left > 0 && --left == 0) stop.request_stop();
        const auto from = std::min(static_cast<std::size_t>(position), bytes_.size());
        const auto count = std::min(static_cast<std::size_t>(size), bytes_.size() - from);
        std::memcpy(data, bytes_.data() + from, count);
        return static_cast<int>(count);
    }
    int left = 0;
    std::stop_source stop;

private:
    std::vector<char> bytes_;
};

} // namespace librestory
