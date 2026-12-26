// SPDX-License-Identifier: GPL-3.0-only
#include "core/edit/subtitles.hpp"

#include <random>
#include <sstream>

#include "core/edit/session.hpp"
#include "tests/check.hpp"

using namespace librestory;

namespace {

void reads() {
    const std::vector<Cue> expected{{1000, 2500, "One"}, {3661004, 3662000, "Two\nlines"}, {3663000, 3664000, "42"}};
    const std::string file = "1\n00:00:01,000 --> 00:00:02,500\nOne\n\n2\n01:01:01,004 --> 01:01:02,000\nTwo\nlines\n\n3\n01:01:03,000 --> 01:01:04,000\n42\n";
    CHECK(readSubtitles(file) == expected);
    CHECK(readSubtitles("\xef\xbb\xbf" + file) == expected);
    for (const char* ending : {"\r\n", "\r"}) {
        std::string other;
        for (const char c : file) c == '\n' ? other += ending : other += c;
        CHECK(readSubtitles(other) == expected);
    }
    // Points, few digits, no hours, positions and no numbers.
    CHECK(readSubtitles("0:0:1.5 --> 00:02,05 X1:40 Y1:20\nA") == (std::vector<Cue>{{1500, 2050, "A"}}));
    CHECK(readSubtitles("00:01 --> 00:02\nA\n00:03 --> 00:04\nB") == (std::vector<Cue>{{1000, 2000, "A"}, {3000, 4000, "B"}}));
    // A number that is a line of the words stays.
    CHECK(readSubtitles("1\n00:01 --> 00:02\nRoom\n101\n\n2\n00:03 --> 00:04\nB") == (std::vector<Cue>{{1000, 2000, "Room\n101"}, {3000, 4000, "B"}}));
    CHECK(readSubtitles("1\n00:01 --> 00:02\nA\n2\n00:03 --> 00:04\nB") == (std::vector<Cue>{{1000, 2000, "A"}, {3000, 4000, "B"}}));
    // An empty line inside a cue is not its end.
    CHECK(readSubtitles("00:01 --> 00:02\nA\n\nB\n") == (std::vector<Cue>{{1000, 2000, "A\nB"}}));
    CHECK(readSubtitles("00:01 --> 00:02\n{\\an8}<I>a</i> <font color=\"#fff\">b</font> 1 < 2 > 0 <3 {x}")[0].text == "a b 1 < 2 > 0 <3 {x}");
    // Not in order, without words, without a duration and damaged.
    CHECK(readSubtitles("00:05 --> 00:06\nB\n\n00:01 --> 00:02\nA\n\n00:07 --> 00:08\n\n00:09 --> 00:09\nC\n\n00:10 -> 00:11\nD\n\n00:x --> 00:11\nE") ==
          (std::vector<Cue>{{1000, 2000, "A"}, {5000, 6000, "B"}}));
    CHECK(readSubtitles("").empty() && readSubtitles("words\n\nmore").empty() && readSubtitles("99999999999999999999:00:00 --> 1:1:1:1").empty());
}

void survivesAnything() {
    std::mt19937 random(5);
    const std::string_view parts[] = {"1", "\n", "\r", "\r\n", "00:00:01,000", " --> ", "-->", ":", ",", ".", "<i>", "<", ">", "{\\", "}", "a", "99:99", "\xc3", " ", "\xef\xbb\xbf"};
    for (int round = 0; round < 20'000; ++round) {
        std::string file;
        for (auto i = random() % 40; i--;) file += parts[random() % std::size(parts)];
        std::int64_t before = 0;
        for (const Cue& cue : readSubtitles(file)) {
            CHECK(cue.start >= before && cue.end > cue.start && !cue.text.empty());
            before = cue.start;
        }
    }
}

void keepsFrames() {
    std::mt19937 random(9);
    for (const Rational& rate : {Rational{24}, Rational(24000, 1001), Rational{25}, Rational(30000, 1001), Rational(60000, 1001), Rational{240}}) {
        Session session = *Session::create(rate, 48000);
        const AssetId any = *session.addAsset({Rational{-100'000}, Rational{100'000}});
        const TrackId track = session.addTrack(TrackKind::Video);
        std::vector<InsertClip> inserts;
        std::int64_t at = 0;
        for (int i = 0; i < 300; ++i) {
            const std::int64_t start = at + static_cast<std::int64_t>(random() % 3 * (random() % 5000));
            at = start + 1 + static_cast<std::int64_t>(random() % 200);
            Clip clip{{}, {}, any, {start, at}, Rational{0}, Rational{1}, false};
            clip.text.content = "Words " + std::to_string(i) + "\n\xc3\xa9";
            inserts.push_back({track, clip});
        }
        CHECK(session.apply(session.revision(), inserts));
        const auto written = cues(*session.snapshot());
        CHECK(written.size() == inserts.size());
        const auto read = readSubtitles(writeSubtitles(written));
        CHECK(read == written);
        const auto shown = captions(read, rate);
        CHECK(shown.size() == inserts.size());
        for (std::size_t i = 0; i < shown.size(); ++i) CHECK(shown[i].frames == inserts[i].clip.frames && shown[i].text == inserts[i].clip.text.content);
        CHECK(session.setState(track, {.muted = true}) && cues(*session.snapshot()).empty());
    }
}

void namesChapters() {
    const Rational rate(30000, 1001);
    Session session = *Session::create(rate, 48000);
    const AssetId any = *session.addAsset({Rational{0}, Rational{10'000}});
    const auto at = [&](std::int64_t second) { return -floor(Rational{-second} * rate); }; // the first frame in it
    CHECK(session.apply(session.revision(), std::vector<InsertClip>{{session.addTrack(TrackKind::Video), {{}, {}, any, {0, at(3700)}, Rational{0}, Rational{1}, false}}}));
    const auto now = [&] { return chapters(*session.snapshot(), "Start"); };
    const auto mark = [&](std::int64_t frame, const char* name) { CHECK(session.setMarker(frame, name)); };
    mark(at(30), "");
    mark(at(40), "  ");
    CHECK(now().text.empty() && !now().complete); // only names count
    mark(at(65), " Setup ");
    CHECK(now().text == "0:00 Start\n1:05 Setup\n" && !now().complete);
    mark(at(3661), "End");
    CHECK(now().text == "0:00 Start\n1:05 Setup\n1:01:01 End\n" && now().complete);
    mark(at(3700), "After the end");
    mark(at(3661) - 1, "Before"); // still in the second before
    CHECK(now().text == "0:00 Start\n1:05 Setup\n1:01:00 Before\n1:01:01 End\n" && !now().complete);
    CHECK(session.setMarker(at(3661) - 1, std::nullopt) && now().complete);
    mark(5, "Hello"); // within the first second
    CHECK(now().text == "0:00 Hello\n1:05 Setup\n1:01:01 End\n" && now().complete);
    mark(at(3691), "Bye"); // 9 seconds before the end
    CHECK(!now().complete);
}

// Words of a fifth of a second for each, with a tenth in between. A number is a pause before the next one.
std::vector<Word> said(const std::string& text) {
    std::vector<Word> words;
    std::int64_t at = 0;
    std::istringstream in(text);
    for (std::string word; in >> word;) {
        if (word[0] >= '0' && word[0] <= '9') {
            at += std::stoi(word);
            continue;
        }
        words.push_back({at, at + 200, word});
        at += 300;
    }
    return words;
}

void groupsWords() {
    CHECK(phrases({}, 42).empty());
    const auto texts = [](const std::string& text, std::size_t most) {
        std::vector<std::string> result;
        for (const Cue& cue : phrases(said(text), most)) result.push_back(cue.text);
        return result;
    };
    using Texts = std::vector<std::string>;
    CHECK(texts("Hello. How are you today, my friend? Fine.", 42) == (Texts{"Hello. How are you today, my friend? Fine."}));
    CHECK(texts("Hello. How are you today, my friend? Fine.", 30) == (Texts{"Hello.", "How are you today, my friend?", "Fine."}));
    // A pause ends a cue, and a short one the end of a sentence.
    CHECK(texts("one two 700 three", 42) == (Texts{"one two", "three"}) && texts("one two 500 three", 42) == (Texts{"one two three"}));
    CHECK(texts("one two. 300 three", 42) == (Texts{"one two.", "three"}) && texts("one two. 200 three", 42) == (Texts{"one two. three"}));
    // Two lines, rather behind a comma.
    CHECK(texts("we go up, and then we go down", 20) == (Texts{"we go up,\nand then we go down"}));
    CHECK(texts("we go up and then we go down", 20) == (Texts{"we go up and\nthen we go down"}));
    // Letters count and not bytes.
    CHECK(texts("\u00e9\u00e9\u00e9\u00e9\u00e9 \u00e9\u00e9\u00e9\u00e9", 10) == (Texts{"\u00e9\u00e9\u00e9\u00e9\u00e9 \u00e9\u00e9\u00e9\u00e9"}));
    CHECK(texts("incomprehensibilities", 12) == (Texts{"incomprehensibilities"}));

    // Shown long enough, but never into the next one.
    CHECK(phrases(said("Yes. 5000 No."), 42) == (std::vector<Cue>{{0, 1000, "Yes."}, {5300, 6300, "No."}}));
    CHECK(phrases(said("Yes. 700 No."), 42).front() == (Cue{0, 1000, "Yes."}));
    CHECK(phrases(std::vector<Word>{{0, 100, "Yes."}, {600, 900, "No."}}, 42).front() == (Cue{0, 600, "Yes."}));

    std::mt19937 random(3);
    for (int round = 0; round < 2000; ++round) {
        std::vector<Word> words;
        std::int64_t at = 0;
        for (auto count = random() % 60; count; --count) {
            Word word{at, 0, std::string(1 + random() % 11, static_cast<char>('a' + random() % 26))};
            if (random() % 6 == 0) word.text += ",.?!"[random() % 4];
            word.end = at += random() % 600;
            at += random() % 10 ? random() % 100 : random() % 3000;
            words.push_back(std::move(word));
        }
        const std::size_t most = 12 + random() % 31;
        std::string all, shown;
        for (const Word& word : words) all += word.text + ' ';
        const auto cues = phrases(words, most);
        for (std::size_t i = 0; i < cues.size(); ++i) {
            const Cue& cue = cues[i];
            CHECK(cue.end >= cue.start && (i == 0 || cues[i - 1].end <= std::max(cue.start, cues[i - 1].start)));
            const auto line = cue.text.find('\n');
            CHECK(std::min(line, cue.text.size()) <= most && (line == cue.text.npos || (cue.text.size() - line - 1 <= most && cue.text.find('\n', line + 1) == cue.text.npos)));
            // Six seconds, and what stays to be read.
            CHECK(cue.end - cue.start <= 6200);
            for (const char c : cue.text) shown += c == '\n' ? ' ' : c;
            shown += ' ';
        }
        CHECK(shown == all);
    }
    Sequence shape;
    CHECK(lettersInLine(shape) == 42);
    std::swap(shape.width, shape.height);
    CHECK(lettersInLine(shape) == 18);
}

} // namespace

int main() {
    groupsWords();
    namesChapters();
    reads();
    survivesAnything();
    keepsFrames();
    CHECK(writeSubtitles(std::vector<Cue>{{0, 1, "A\n\n B \r\n"}, {36'000'000, 36'000'999, "C"}}) ==
          "1\r\n00:00:00,000 --> 00:00:00,001\r\nA\r\nB\r\n\r\n2\r\n10:00:00,000 --> 10:00:00,999\r\nC\r\n\r\n");
    // Too short for a frame, overlapping, and at the same time.
    const auto shown = captions(std::vector<Cue>{{0, 1, "a"}, {1000, 5000, "b"}, {2000, 3000, "c"}, {2001, 4000, "d"}}, {25});
    CHECK(shown.size() == 3 && shown[0].frames == (Range{0, 1}) && shown[1].frames == (Range{25, 50}) && shown[2].frames == (Range{50, 100}) && shown[2].text == "c\nd");
}
