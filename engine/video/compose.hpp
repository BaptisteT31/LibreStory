// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <span>

#include "core/edit/model.hpp"
#include "engine/media/media.hpp"

namespace librestory {

struct Drawing {
    const Image* picture; // already reduced to about its size on the canvas
    Placement placement;
    // Below 1 this is a crossfade from the drawing before it: both are drawn over
    // the same background, and this is the share of the second result.
    Rational share{1};
    // With such a share, the second result comes in from one side instead of everywhere at
    // once, behind a soft edge of a fiftieth of the canvas.
    enum class Wipe { None, Right, Left, Down, Up }; // where the edge moves
    // Instead of the picture: hides what the drawings before it show in a rectangle.
    // Only colors from inside the rectangle spread in it.
    Cover cover = {};
    Blend blend = Blend::Normal; // of the picture with what is below it
    Wipe wipe = Wipe::None;
    bool mirrored = false; // left and right of the picture change places, not of its crop
    Edge edge = {};        // not of a cover
};

// Draws the pictures over black, bottom to top. This is the reference that a GPU
// version has to match. Opacity mixes light, not the coded values, so a half
// transparent white over black looks half as bright. Blend works on the coded values, as
// in other editors, and opacity then mixes its result with what is below.
// ponytail: only the edges of a picture that is turned or has an Edge are smoothed. The others matter once a
// position is animated.
Image compose(std::span<const Drawing>, int width, int height);

// True if nothing below this picture can be seen.
bool covers(const Drawing&, int width, int height);

} // namespace librestory
