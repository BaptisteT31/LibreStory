// SPDX-License-Identifier: GPL-3.0-only
// Microkernel on trusted, caller-owned buffers. Each slot contains an AV pair.
#include <cstdint>
#include <span>

using I = std::int64_t;
struct Clip { I start, length, source; };
struct Edit { I pair, roll, slip; };
static_assert(sizeof(Clip) == 24 && sizeof(Edit) == 24);

extern "C" __declspec(dllexport) I replay(Clip* data, size_t count,
                                         const Edit* edits, size_t n) {
    std::span<Clip> clips(data, count);
    I rejected = 0;
    for (auto [pair, roll, slip] : std::span(edits, n)) {
        // Six AV lanes interleaved by time. Roll affects the next pair on this lane.
        if (pair < 0 || count < 14 || size_t(pair) > (count - 14) / 2 ||
            roll < -8 || roll > 8 || slip < -8 || slip > 8) {
            ++rejected;
            continue;
        }
        auto i = size_t(pair) * 2;
        auto& a = clips[i];
        auto& b = clips[i + 12];
        if (a.length + roll < 1 || b.length - roll < 1 ||
            a.source + slip < 0 || b.source + roll < 0) {
            ++rejected;
            continue;
        }
        for (auto j : {i, i + 1}) {
            clips[j].length += roll;
            clips[j].source += slip;
            clips[j + 12].start += roll;
            clips[j + 12].source += roll;
            clips[j + 12].length -= roll;
        }
    }
    return rejected;
}
