// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/edit/model.hpp"
#include "engine/media/media.hpp"

namespace librestory {

// The picture with other colors. The opacity of its pixels stays.
//
// In this order, on coded values from 0 to 1: warmth multiplies red by 1 + w / 4 and
// blue by 1 - w / 4. Brightness is the power 2^-b, so black and white stay. Contrast
// scales the distance from the middle by 1 + c, and saturation that from the gray of
// the same luminance (BT.709 weights) by 1 + s.
Image graded(const Image&, const Grade&);

} // namespace librestory
