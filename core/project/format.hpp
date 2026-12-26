// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string>
#include <string_view>

#include "core/edit/session.hpp"

// Text form of a project. Integers and exact fractions only, so a value never
// changes on a round trip. docs/PROJECT_FORMAT.md describes it.
namespace librestory::format {

inline constexpr std::int64_t schema = 31; // 1 had no media files, 2 no canvas and no placement, 3 no levels, 4 no crossfade, 5 no mute and solo, 6 no text, 7 no markers, 8 no cover, 9 no balance, 10 no path, 11 no lowCut, 12 no even, 13 no smooth, 14 no under, 15 no grade, 16 no keepPitch, 17 no line, 18 no noGreen and noBlue, 19 no denoise, 20 no tone, 21 no blend, 22 no shadows and highlights, 23 no font, bold and outline, 24 no look, 25 no curves, 26 no ramp, 27 no crossing, 28 no turn and no mirror, 29 no edge, 30 no space

// CRC-64/XZ. Detects accidental damage. It is not a protection against forgery.
std::uint64_t checksum(std::string_view, std::uint64_t previous = 0);

std::string manifest(const Session&);
// Damaged, NewerVersion or the reason why the content is not a valid edit.
Result<Session> readManifest(std::string_view);

// False for an intact manifest of an older schema.
bool isCurrent(std::string_view manifest);

struct Record {
    std::uint64_t revision = 0;
    std::uint64_t nextId = 0;
    std::vector<ClipChange> changes;
};
// One journal line without its checksum and newline.
std::string record(const Record&);
Result<Record> readRecord(std::string_view);

} // namespace librestory::format
