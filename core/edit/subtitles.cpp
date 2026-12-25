// SPDX-License-Identifier: GPL-3.0-only
#include "core/edit/subtitles.hpp"

#include <algorithm>
#include <cstdio>
#include <optional>

#include "core/edit/session.hpp"

namespace librestory {
namespace {

constexpr std::string_view spaces = " \t\r\f\v";
constexpr std::int64_t hour = 3'600'000;

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(spaces);
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

bool digit(char c) { return c >= '0' && c <= '9'; }

bool isNumber(std::string_view text) { return !text.empty() && std::ranges::all_of(text, digit); }

// 00:01:02,345. Some programs write a point, fewer digits or no hours.
std::optional<std::int64_t> moment(std::string_view& text) {
    const auto number = [&](std::size_t most, std::size_t* length = nullptr) -> std::optional<std::int64_t> {
        std::size_t used = 0;
        std::int64_t value = 0;
        for (; used < text.size() && digit(text[used]); ++used) {
            if (used == most) return std::nullopt;
            value = value * 10 + (text[used] - '0');
        }
        if (!used) return std::nullopt;
        text.remove_prefix(used);
        if (length) *length = used;
        return value;
    };
    std::int64_t seconds = 0;
    for (int part = 0;; ++part) {
        const auto value = number(4);
        if (!value || part == 3) return std::nullopt;
        seconds = seconds * 60 + *value;
        if (text.empty() || text.front() != ':') {
            if (part == 0) return std::nullopt;
            break;
        }
        text.remove_prefix(1);
    }
    std::int64_t thousandths = 0;
    if (!text.empty() && (text.front() == ',' || text.front() == '.')) {
        text.remove_prefix(1);
        std::size_t length = 0;
        const auto value = number(3, &length);
        if (!value) return std::nullopt;
        thousandths = *value * (length == 1 ? 100 : length == 2 ? 10 : 1);
    }
    return seconds * 1000 + thousandths;
}

struct Times {
    std::int64_t start, end;
};

std::optional<Times> times(std::string_view line) {
    line = trimmed(line);
    const auto start = moment(line);
    line = trimmed(line);
    if (!start || !line.starts_with("-->")) return std::nullopt;
    line = trimmed(line.substr(3));
    const auto end = moment(line);
    if (!end || (!line.empty() && spaces.find(line.front()) == spaces.npos)) return std::nullopt;
    return Times{*start, *end}; // a position may follow
}

// Without <i>, <font color=…> and {\an8}. Other angle brackets are words.
std::string plain(std::string_view text) {
    std::string result;
    while (!text.empty()) {
        std::size_t length = 0;
        if (text.starts_with("{\\")) {
            if (const auto end = text.find('}'); end != text.npos) length = end + 1;
        } else if (text.front() == '<') {
            const auto end = text.find('>');
            std::string name;
            for (std::size_t i = text.starts_with("</") ? 2 : 1; i < std::min(end, text.size()) && text[i] != ' '; ++i)
                name += static_cast<char>(text[i] >= 'A' && text[i] <= 'Z' ? text[i] + 32 : text[i]);
            if (end != text.npos && (name == "b" || name == "i" || name == "u" || name == "s" || name == "font")) length = end + 1;
        }
        if (!length) {
            result += text.front();
            length = 1;
        }
        text.remove_prefix(length);
    }
    return result;
}

std::string stamp(std::int64_t time) {
    char text[40];
    std::snprintf(text, sizeof text, "%02lld:%02d:%02d,%03d", static_cast<long long>(time / hour), static_cast<int>(time / 60'000 % 60),
                  static_cast<int>(time / 1000 % 60), static_cast<int>(time % 1000));
    return text;
}

} // namespace

std::vector<Cue> readSubtitles(std::string_view file) {
    if (file.starts_with("\xef\xbb\xbf")) file.remove_prefix(3);
    std::vector<std::string_view> lines;
    while (!file.empty()) {
        const auto end = std::min(file.find_first_of("\r\n"), file.size());
        lines.push_back(trimmed(file.substr(0, end)));
        file.remove_prefix(std::min(file.size(), end + (file.substr(end).starts_with("\r\n") ? 2 : 1)));
    }
    std::vector<Cue> cues;
    for (std::size_t i = 0; i < lines.size();) {
        const auto found = times(lines[i++]);
        if (!found) continue;
        const std::size_t first = i;
        while (i < lines.size() && !times(lines[i])) ++i;
        std::size_t last = i;
        // The number of the next cue is not a part of this one, also if the empty line
        // before it is missing.
        if (i < lines.size() && last > first && isNumber(lines[last - 1])) --last;
        std::string words;
        for (std::size_t line = first; line < last; ++line) {
            const std::string text = plain(lines[line]);
            if (trimmed(text).empty()) continue;
            if (!words.empty()) words += '\n';
            words += text;
        }
        if (!words.empty() && found->end > found->start) cues.push_back({found->start, found->end, std::move(words)});
    }
    std::ranges::stable_sort(cues, {}, &Cue::start);
    return cues;
}

std::string writeSubtitles(std::span<const Cue> cues) {
    std::string file;
    int number = 0;
    for (const Cue& cue : cues) {
        file += std::to_string(++number) + "\r\n" + stamp(cue.start) + " --> " + stamp(cue.end) + "\r\n";
        // An empty line would end the cue.
        for (std::string_view rest = cue.text; !rest.empty();) {
            const auto end = std::min(rest.find('\n'), rest.size());
            if (const auto line = trimmed(rest.substr(0, end)); !line.empty()) file.append(line).append("\r\n");
            rest.remove_prefix(std::min(rest.size(), end + 1));
        }
        file += "\r\n";
    }
    return file;
}

std::vector<Cue> cues(const Sequence& sequence) {
    std::vector<Cue> result;
    const auto time = [&](std::int64_t frame) { return floor(Rational{frame} / sequence.rate * Rational{1000} + Rational(1, 2)); };
    for (const auto& track : sequence.tracks) {
        if (track->kind != TrackKind::Video || !active(sequence, *track)) continue;
        for (const Clip& clip : track->clips)
            if (clip.text.content.find_first_not_of(" \t\r\n") != std::string::npos)
                result.push_back({time(clip.frames.start), time(clip.frames.end), clip.text.content});
    }
    std::ranges::stable_sort(result, {}, &Cue::start);
    return result;
}

std::vector<Caption> captions(std::span<const Cue> cues, const Rational& rate) {
    const auto frame = [&](std::int64_t time) { return floor(Rational(time, 1000) * rate + Rational(1, 2)); };
    std::vector<Caption> result;
    for (const Cue& cue : cues) {
        const std::int64_t start = frame(cue.start), end = std::max(start + 1, frame(cue.end));
        if (!result.empty() && result.back().frames.start == start) {
            result.back().text += '\n' + cue.text;
            result.back().frames.end = std::max(result.back().frames.end, end);
            continue;
        }
        if (!result.empty()) result.back().frames.end = std::min(result.back().frames.end, start);
        result.push_back({{start, end}, cue.text});
    }
    return result;
}

Chapters chapters(const Sequence& sequence, std::string_view start) {
    const auto seconds = [&](std::int64_t frame) { return floor(Rational{frame} / sequence.rate); };
    const std::int64_t end = lengthOf(sequence);
    std::vector<std::pair<std::int64_t, std::string_view>> lines;
    for (const auto& [frame, name] : sequence.markers)
        if (const auto title = trimmed(name); !title.empty() && frame < end) lines.emplace_back(seconds(frame), title);
    if (lines.empty()) return {};
    if (lines.front().first > 0) lines.emplace(lines.begin(), 0, start);
    Chapters result{{}, lines.size() >= 3};
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& [at, title] = lines[i];
        if ((i + 1 < lines.size() ? lines[i + 1].first : seconds(end)) - at < 10) result.complete = false;
        const auto two = [](std::int64_t value) { return (value < 10 ? "0" : "") + std::to_string(value); };
        result.text += at < 3600 ? std::to_string(at / 60) : std::to_string(at / 3600) + ':' + two(at / 60 % 60);
        result.text.append(":").append(two(at % 60)).append(" ").append(title).append("\n");
    }
    return result;
}

} // namespace librestory
