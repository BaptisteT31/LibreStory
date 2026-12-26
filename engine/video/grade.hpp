// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/edit/model.hpp"
#include "engine/media/media.hpp"

namespace librestory {

// The picture with other colors. The opacity of its pixels stays, except for noGreen and
// noBlue.
//
// In this order, on coded values from 0 to 1. With noGreen = n above 0, a pixel whose green
// is e above its red and its blue is transparent from e = h on, opaque up to e = h / 4, and
// even in between, where h = .42 - .4 n. Its green is lowered by e, so that no green light
// stays at the edges. noBlue is the same for blue. Then warmth multiplies red by 1 + w / 4 and
// blue by 1 - w / 4. Brightness is the power 2^-b, so black and white stay. Shadows
// then add p v (1 - v)^3, mostly around v = 1/4, with p = 2 s above 0 and p = s below.
// Highlights add q v^3 (1 - v), mostly around v = 3/4, with q = 2 h below 0 and q = h above.
// Black and white stay again, and of two grays the lighter one never becomes the darker. Contrast
// scales the distance from the middle by 1 + c. The curve of each color and then the one for
// all of them follow, and saturation scales the distance from the gray of
// the same luminance (BT.709 weights) by 1 + s.
Image graded(const Image&, const Grade&);

// What a curve makes of a value from 0 to 1: a smooth line through all points that does not
// go higher or lower than the points at its sides (cubic, by Fritsch and Butland, as in
// SciPy and in the "pchip" of FFmpeg). It is level before the first point and after the last one.
std::vector<double> curved(const std::vector<CurvePoint>&, std::vector<double> values);

} // namespace librestory
