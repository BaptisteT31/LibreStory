// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <string_view>
#include <vector>

#include "core/result.hpp"
#include "engine/media/media.hpp"

namespace librestory {

// A look from a .cube file, as color programs write them: a table that gives new
// colors for old ones.
struct Cube {
    int size = 0;       // entries along each axis
    bool solid = false; // size^3 colors, red changes first, or else size values for each channel
    std::array<float, 3> low{0, 0, 0}, high{1, 1, 1}; // the colors at both ends
    std::vector<std::array<float, 3>> colors;
};

inline constexpr std::size_t largestCube = 128u << 20; // bytes of a file

// UnsupportedMedia if it is not a complete table of a usual size.
Result<Cube> readCube(std::string_view file);

// The picture with the colors of a look, from none at strength 0 to all of it at 1.
// Between the entries of a solid table, the tetrahedron around a color decides, as in
// other programs. The opacity stays.
Image looking(const Image&, const Cube&, double strength);

} // namespace librestory
