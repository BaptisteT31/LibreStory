// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/edit/model.hpp"

// SubRip files (.srt), as UTF-8.
namespace librestory {

struct Cue {
    std::int64_t start = 0, end = 0; // milliseconds
    std::string text = {};           // lines separated by \n, without formatting tags
    friend bool operator==(const Cue&, const Cue&) = default;
};

// Every cue that has words and a duration, by start time. Damaged parts are
// skipped, because many files have some.
std::vector<Cue> readSubtitles(std::string_view);
std::string writeSubtitles(std::span<const Cue>);

// The texts of the tracks that are shown, by start time.
std::vector<Cue> cues(const Sequence&);

struct Caption {
    Range frames;
    std::string text;
};
// On the frames of a sequence. One track cannot show two at once, so a cue ends
// where the next one starts, and cues that start together become one.
std::vector<Caption> captions(std::span<const Cue>, const Rational& rate);

// One word that was said, with the punctuation behind it.
struct Word {
    std::int64_t start = 0, end = 0; // milliseconds
    std::string text = {};
    friend bool operator==(const Word&, const Word&) = default;
};

// Cues that can be read while the words, in order of time, are being said. A cue has
// at most two lines of so many letters and lasts at most 6 seconds. It ends with a
// sentence or a pause if possible, and otherwise at a comma or near the middle.
std::vector<Cue> phrases(std::span<const Word>, std::size_t letters);
// Letters that fit in one line of such a cue, for the usual size of subtitles.
std::size_t lettersInLine(const Sequence&);

// The markers that have a name, as the lines of a video description from which YouTube
// makes chapters. The first one has to be at 0:00, so a line for the start is added
// when no marker is there.
struct Chapters {
    std::string text;
    bool complete = false; // at least three, each 10 seconds or longer, as YouTube wants
};
Chapters chapters(const Sequence&, std::string_view start);

} // namespace librestory
