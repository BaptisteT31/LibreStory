// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "workers/media/protocol.hpp"

// Messages between the editor and its speech process.
namespace librestory::protocol {

enum class SpeechRequest : std::uint32_t {
    Load,  // number of the lent model
    Sound, // 16-bit samples, which are added to those that wait
    Hear,  // answers the words in the samples that wait, and forgets the samples
};

inline constexpr int speechRate = 16000; // samples a second, one channel

} // namespace librestory::protocol
