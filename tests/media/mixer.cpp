// SPDX-License-Identifier: GPL-3.0-only
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <string>
#include <random>

#include "core/edit/session.hpp"
#include "engine/audio/loudness.hpp"
#include "engine/audio/mixer.hpp"
#include "tests/check.hpp"
#include "tests/media/fixture.hpp"

using namespace librestory;
namespace fs = std::filesystem;

namespace {

constexpr int length = 96000;

double tone(double seconds, double hz) { return .5 * std::sin(2 * std::numbers::pi * hz * seconds); }

struct Edit {
    Session session;
    TrackId track;
    AssetId asset;
    bool apply(const Command& command) { return static_cast<bool>(session.apply(session.revision(), command)); }
    bool apply(const InsertClip& clip) { return apply(Command{std::vector{clip}}); }
};

Edit edit(Rational rate, int hz, Rational end = Rational{2}) {
    Session session = *Session::create({rate}, hz);
    const TrackId track = session.addTrack(TrackKind::Audio);
    const AssetId asset = *session.addAsset({Rational{0}, end});
    return {std::move(session), track, asset};
}

Mixer mixer(const Edit& edit, const fs::path& file) {
    Mixer made;
    made.load(edit.session.snapshot(), {{edit.asset, file}});
    return made;
}

// The soft start and end of a sound that is cut off: a squared sine of 5 ms.
double edge(std::int64_t since, std::int64_t left, int hz = 48000) {
    const auto share = [&](std::int64_t samples) {
        const double part = (static_cast<double>(samples) + .5) / (hz * .005);
        return part >= 1 ? 1. : (1 - std::cos(std::numbers::pi * part)) / 2;
    };
    return share(since) * share(left);
}
constexpr std::int64_t never = 1 << 30;

bool near(float got, double want, double soft) { return std::abs(static_cast<double>(got) - want * soft) <= (soft == 1 ? 0 : 1e-7); } // exact outside the edges

} // namespace

int main() {
    const fs::path folder = fs::temp_directory_path() / ("librestory-mixer-" + std::to_string(std::hash<std::string>{}(fs::current_path().string()))); // another build can run at the same time
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path file = folder / "noise.wav", sine = folder / "sine.wav";
    // Unrelated neighbors, so an offset of one sample cannot pass.
    std::mt19937 random(5);
    AudioFixture noise;
    noise.samples.resize(length * 2);
    for (auto& value : noise.samples) value = static_cast<float>(static_cast<int>(random() % 30000) - 15000) / 32768.f;
    write(file, noise);
    AudioFixture wave;
    wave.codec = "pcm_f32le";
    for (int i = 0; i < length; ++i) {
        wave.samples.push_back(static_cast<float>(tone(i / 48000., 1000)));
        wave.samples.push_back(static_cast<float>(tone(i / 48000., 5000)));
    }
    write(sine, wave);
    const auto source = [&](std::int64_t sample, int channel) {
        return sample < 0 || sample >= length ? 0.f : noise.samples[static_cast<std::size_t>(sample * 2 + channel)];
    };

    { // Same rate: exact copies, also reversed, with silence around and soft cuts.
        Edit e = edit(Rational{25}, 48000);
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {5, 30}, Rational{1, 5}, Rational{1}, false}}));
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {30, 40}, Rational{1, 2}, Rational{1}, true}}));
        Mixer m = mixer(e, file);
        const auto check = [&](std::int64_t first, int count) {
            const auto got = m.read(first, count);
            CHECK(got && got->size() == static_cast<std::size_t>(count) * 2);
            for (int i = 0; i < count * 2; ++i) {
                const std::int64_t n = first + i / 2;
                double want = 0, soft = 1;
                if (n >= 5 * 1920 && n < 30 * 1920) {
                    want = static_cast<double>(source(n - 5 * 1920 + 9600, i % 2));
                    soft = edge(n - 5 * 1920, 30 * 1920 - 1 - n);
                } else if (n >= 30 * 1920 && n < 40 * 1920) {
                    want = static_cast<double>(source(24000 + 40 * 1920 - 1 - n, i % 2));
                    soft = edge(n - 30 * 1920, 40 * 1920 - 1 - n);
                }
                CHECK(near((*got)[static_cast<std::size_t>(i)], want, soft));
            }
        };
        check(0, 90000);
        for (std::int64_t at = 0; at < 90000; at += 1024) check(at, 1024);
        for (int i = 0; i < 100; ++i) check(random() % 80000, static_cast<int>(1 + random() % 5000));
        CHECK(m.failed().empty());
    }

    { // Volume and fades, sample by sample and however the requests are cut.
        const Rational rate{30000, 1001};
        Edit e = edit(rate, 48000);
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {10, 50}, Rational{0}, Rational{1}, false, {}, {Rational(3, 2), 7, 12}}}));
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {50, 55}, Rational{0}, Rational{1}, false, {}, {Rational{0}, 0, 0}}}));
        Mixer m = mixer(e, file);
        const auto all = m.read(0, 90000);
        CHECK(all);
        const std::int64_t first = *sampleBoundary(10, rate, 48000), last = *sampleBoundary(50, rate, 48000);
        for (std::int64_t n = 0; n < 90000; ++n) {
            const double moment = static_cast<double>(n) / 48000 * 30000 / 1001 - 10;
            const double share = std::clamp(std::min(moment / 7, (40 - moment) / 12), 0., 1.);
            // The clip starts between two samples, so its sound is interpolated. Compare with the same clip at full level.
            CHECK((n >= first && n < last) || (*all)[static_cast<std::size_t>(n * 2)] == 0);
            if (share == 0) CHECK((*all)[static_cast<std::size_t>(n * 2)] == 0);
        }
        CHECK(e.apply(PlaceClip{e.session.snapshot()->tracks[0]->clips[0].id, {}, Levels{}}));
        const auto full = mixer(e, file).read(0, 90000);
        CHECK(full);
        for (std::int64_t i = first * 2; i < last * 2; ++i) {
            const double moment = static_cast<double>(i / 2) / 48000 * 30000 / 1001 - 10;
            const double share = std::clamp(std::min(moment / 7, (40 - moment) / 12), 0., 1.);
            const double soft = edge(never, last - 1 - i / 2); // only without the fades, and not at the start of the file
            CHECK(std::abs(static_cast<double>((*all)[static_cast<std::size_t>(i)]) * soft - 1.5 * share * static_cast<double>((*full)[static_cast<std::size_t>(i)])) < 1e-6);
        }
        std::vector<float> pieces;
        for (int at = 0; at < 90000; at += 1000) {
            const auto piece = m.read(at, 1000);
            CHECK(piece);
            pieces.insert(pieces.end(), piece->begin(), piece->end());
        }
        CHECK(pieces == *all);
    }

    { // A balance lowers one side and leaves the other as it is, also between two samples.
        for (const Rational& speed : {Rational{1}, Rational(9, 10)}) {
            Edit e = edit(Rational{25}, 48000);
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 25}, Rational{0}, speed, false}}));
            const ClipId id = e.session.snapshot()->tracks[0]->clips[0].id;
            const auto middle = mixer(e, file).read(0, 48000);
            CHECK(middle);
            for (const auto& [balance, left, right] : {std::tuple{Rational{-1}, 1., 0.}, {Rational(-1, 4), 1., .75}, {Rational(1, 2), .5, 1.}, {Rational{1}, 0., 1.}}) {
                CHECK(e.apply(PlaceClip{id, {}, Levels{Rational{1}, 0, 0, 0, balance}}));
                const auto got = mixer(e, file).read(0, 48000);
                CHECK(got);
                for (std::size_t i = 0; i < got->size(); ++i)
                    CHECK(std::abs(static_cast<double>((*got)[i]) - (i % 2 ? right : left) * static_cast<double>((*middle)[i])) < 1e-6);
            }
        }
    }

    { // A low cut takes away what lies below it and leaves the rest where it was.
        for (const int rate : {8000, 44100, 48000, 96000})
            for (const int below : {10, 80, 500})
                // One tone at a time on the left, and a constant value on the right.
                for (const double part : {.25, .5, 1., 1.5, 2., 5.}) {
                    const LowCut filter(rate, below);
                    const std::int64_t first = -1234, reach = filter.reach();
                    std::vector<float> input;
                    const auto value = [&](std::int64_t n) { return static_cast<float>(tone(static_cast<double>(n) / rate, below * part)); };
                    for (std::int64_t n = first - reach; n < first + rate + reach; ++n) {
                        input.push_back(value(n));
                        input.push_back(.25f);
                    }
                    const auto got = filter.apply(input.data(), first, rate);
                    CHECK(got.size() == static_cast<std::size_t>(rate) * 2);
                    double most = 0;
                    for (std::int64_t n = 0; n < rate; ++n) {
                        const double want = part <= .5 ? 0 : (part == 1 ? .5 : 1) * static_cast<double>(value(first + n));
                        most = std::max(most, std::abs(static_cast<double>(got[static_cast<std::size_t>(n * 2)]) - want));
                        CHECK(std::abs(got[static_cast<std::size_t>(n * 2 + 1)]) < 1e-5f);
                    }
                    if (rate == 48000 && below == 80) std::printf("%.0f Hz through a low cut at 80 Hz: off by at most %.5f of .5\n", below * part, most);
                    CHECK(most < .002);
                }
        // The mixer uses it on the file, before the clip changes its volume.
        Edit e = edit(Rational{25}, 48000);
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 25}, Rational{1, 2}, Rational{1}, false, {}, {Rational(1, 2), 0, 0, 0, Rational{0}, 80}}}));
        const auto got = mixer(e, file).read(0, 48000);
        const LowCut filter(48000, 80);
        const auto want = filter.apply(noise.samples.data() + (24000 - filter.reach()) * 2, 24000, 48000);
        CHECK(got);
        for (std::size_t i = 0; i < want.size(); ++i) CHECK(near((*got)[i], static_cast<double>(want[i] / 2), edge(static_cast<std::int64_t>(i / 2), 47999 - static_cast<std::int64_t>(i / 2))));
    }

    { // Each part of the tone changes its frequencies, by exactly its decibels, and no others.
        for (const int rate : {8000, 44100, 48000, 96000}) {
            const Equalizer equalizer(rate);
            const Tone tone_{-12, 6, -3};
            for (const auto& [hz, decibels] : {std::pair{0., -12.}, {60., -12.}, {100., -12.}, {400., 0.}, {500., 0.}, {2000., 6.}, {2500., 6.}, {10000., -3.}, {16000., -3.}}) {
                if (hz >= rate / 2) continue;
                const std::int64_t first = 777, reach = equalizer.reach();
                std::vector<float> input;
                const auto value = [&, hz = hz](std::int64_t n) { return static_cast<float>(hz == 0 ? .25 : tone(static_cast<double>(n) / rate, hz)); };
                for (std::int64_t n = first - reach; n < first + rate / 4 + reach; ++n) {
                    input.push_back(value(n));
                    input.push_back(-value(n));
                }
                const auto got = equalizer.apply(input.data(), first, rate / 4, tone_);
                CHECK(got.size() == static_cast<std::size_t>(rate / 4) * 2);
                double most = 0;
                for (std::int64_t n = 0; n < rate / 4; ++n)
                    for (std::size_t c = 0; c < 2; ++c)
                        most = std::max(most, std::abs(static_cast<double>(got[static_cast<std::size_t>(n) * 2 + c]) - (c ? -1 : 1) * std::pow(10, decibels / 20) * static_cast<double>(value(first + n))));
                if (rate == 48000) std::printf("Tone at %.0f Hz, %+.0f dB: off by at most %.5f\n", hz, decibels, most);
                CHECK(most < .003);
            }
        }
    }

    { // A noise that is always there gets lower, and a voice stays. Also across a cut, at the
      // ends of the file, and however it is read.
        for (const int rate : {48000, 44100, 16000}) {
            AudioFixture room;
            room.codec = "pcm_f32le";
            room.rate = rate;
            std::normal_distribution<double> hiss;
            std::vector<double> voice;
            for (int i = 0; i < 10 * rate; ++i) {
                const double at = static_cast<double>(i) / rate;
                double says = 0; // three syllables a second and a pause every two seconds
                if (std::fmod(at, 2) < 1.3)
                    for (int h = 1; h <= 10; ++h) says += .1 / h * std::sin(2 * std::numbers::pi * 150 * h * at) * std::max(0., std::sin(2 * std::numbers::pi * 3 * at));
                voice.push_back(says);
                for (int c = 0; c < 2; ++c) room.samples.push_back(static_cast<float>(says + (c ? .5 : 1) * .01 * hiss(random)));
            }
            const fs::path noisy = folder / ("noisy" + std::to_string(rate) + ".wav");
            write(noisy, room);
            Edit e = edit(Rational{25}, rate, Rational{10});
            Clip clip{{}, {}, e.asset, {0, 250}, Rational{0}, Rational{1}, false};
            clip.levels.denoise = 12;
            CHECK(e.apply(InsertClip{e.track, clip}));
            const auto listen = [&](int count) {
                Mixer m = mixer(e, noisy);
                std::vector<float> all;
                for (int at = 0; at < 10 * rate; at += count) {
                    const auto part = m.read(at, std::min(count, 10 * rate - at));
                    CHECK(part);
                    all.insert(all.end(), part->begin(), part->end());
                }
                return all;
            };
            const auto quiet = listen(rate);
            const auto lower = [&](double seconds, std::size_t c) { // in dB, over .3 s
                double before = 0, after = 0;
                for (auto i = static_cast<std::size_t>(seconds * rate); i < static_cast<std::size_t>((seconds + .3) * rate); ++i) {
                    const auto was = static_cast<double>(room.samples[i * 2 + c]), is = static_cast<double>(quiet[i * 2 + c]);
                    before += was * was;
                    after += is * is;
                }
                return 10 * std::log10(before / after);
            };
            for (const double at : {1.5, 3.5, 5.5, 7.5, 9.68}) // the last one until the end
                for (const std::size_t c : {0u, 1u}) CHECK(std::abs(lower(at, c) - 12) < .5);
            // What remains beside the voice is less than half as loud, and the voice as loud as before.
            double was = 0, is = 0, both = 0, own = 0;
            for (std::size_t i = 0; i < voice.size(); ++i) {
                if (std::fmod(static_cast<double>(i) / rate, 2) >= 1.3) continue;
                was += std::pow(static_cast<double>(room.samples[i * 2]) - voice[i], 2);
                is += std::pow(static_cast<double>(quiet[i * 2]) - voice[i], 2);
                both += voice[i] * static_cast<double>(quiet[i * 2]);
                own += voice[i] * voice[i];
            }
            std::printf("Less noise at %d Hz: %.1f dB lower beside the voice, which keeps %.3f of its level\n", rate, 10 * std::log10(was / is), both / own);
            CHECK(10 * std::log10(was / is) > 6 && std::abs(both / own - 1) < .01);
            CHECK(listen(rate / 7) == quiet);
            CHECK(e.apply(SplitClip{e.session.snapshot()->tracks[0]->clips[0].id, 77}) && listen(rate / 3) == quiet);
            // Another strength starts from the same noise.
            Mixer kept = mixer(e, noisy);
            CHECK(kept.read(0, rate));
            CHECK(e.apply(SetDenoise{{e.session.snapshot()->tracks[0]->clips[0].id, e.session.snapshot()->tracks[0]->clips[1].id}, 24}));
            kept.load(e.session.snapshot(), {{e.asset, noisy}});
            CHECK(*kept.read(0, rate) == *mixer(e, noisy).read(0, rate));
            // With the other effects, at another speed too, their old results are not used again.
            if (rate != 48000) continue;
            const ClipId head = e.session.snapshot()->tracks[0]->clips[0].id;
            Levels levels = clip.levels;
            levels.lowCut = 80;
            levels.even = Rational(1, 2);
            levels.usual = Rational{-25};
            CHECK(e.apply(PlaceClip{head, {}, levels}));
            for (const int round : {0, 1, 2, 3}) {
                const bool faster = round >= 2;
                if (round == 2) CHECK(e.apply(SpeedClip{head, Rational(5, 4), false, true}));
                Mixer changed = mixer(e, noisy);
                CHECK(changed.read(0, rate));
                CHECK(round % 2 ? e.apply(SetTone{{head}, {-6, round, 2}}) : e.apply(SetDenoise{{head}, faster ? 9 : 30}));
                changed.load(e.session.snapshot(), {{e.asset, noisy}});
                CHECK(*changed.read(0, rate) == *mixer(e, noisy).read(0, rate));
            }
            Mixer timed = mixer(e, noisy);
            timed.prepare(0); // as playback does
            double longest = 0, begun = 0, whole = 0;
            for (int at = 0; at < 2 * rate; at += rate / 50) {
                const auto before = std::chrono::steady_clock::now();
                CHECK(timed.read(at, rate / 50));
                const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count();
                (at ? longest : begun) = std::max(at ? longest : 0, took);
                whole += took;
            }
            std::printf("2 s with all effects at another speed: %.1f ms, the first 20 ms in %.1f ms, the longest later in %.1f ms\n", whole, begun, longest);
        }
    }

    { // Steady tones: how far each level is from the usual one, and what becomes of it.
        for (const int rate : {8000, 44100, 48000}) {
            const Leveler leveler(rate);
            const std::int64_t first = -777, reach = leveler.reach();
            for (const auto& [away, share, want] : {std::tuple{-6., .5, 3.}, {-6., 1., 6.}, {-15., 1., 12.}, {-25., 1., 6.}, {-35., 1., 0.}, {0., 1., 0.}, {10., 1., -10.}, {40., .5, -12.}}) {
                std::vector<float> input;
                for (std::int64_t n = first - reach; n < first + 5000 + reach; ++n)
                    for (int c = 0; c < 2; ++c) input.push_back(static_cast<float>(2 * tone(static_cast<double>(n) / rate, 1000) * std::pow(10, (away - 20) / 20)));
                const auto heard = [&](std::int64_t from, std::int64_t to) {
                    CHECK(from >= first - reach && to <= first + 5000 + reach);
                    return std::vector<float>(input.begin() + (from - first + reach) * 2, input.begin() + (to - first + reach) * 2);
                };
                Leveler::Powers powers;
                const auto got = leveler.gains(first, 5000, share, -20, powers, heard);
                CHECK(got.size() == 5000);
                for (const double gain : got) CHECK(std::abs(20 * std::log10(gain) - want) < .1); // a tone is not exactly at its nominal loudness
            }
            // A constant offset is not heard, wherever the loudness filter starts.
            const auto offset = [&](std::int64_t from, std::int64_t to) {
                std::vector<float> sound;
                for (std::int64_t n = from; n < to; ++n)
                    for (int c = 0; c < 2; ++c) sound.push_back(static_cast<float>(.5 + .2 * tone(static_cast<double>(n) / rate, 1000)));
                return sound;
            };
            Leveler::Powers shifted;
            for (const double gain : leveler.gains(0, rate, 1, -14, shifted, offset)) CHECK(std::abs(20 * std::log10(gain) - 6) < .2);
            Leveler::Powers powers;
            const auto silence = [](std::int64_t from, std::int64_t to) { return std::vector<float>(static_cast<std::size_t>(to - from) * 2); };
            CHECK(std::ranges::all_of(leveler.gains(0, 100, 1, -20, powers, silence), [](double gain) { return gain == 1; }));
        }
    }

    { // Words of noise at three levels with pauses. The estimate on screen is close to what is heard.
        std::vector<float> words;
        const int hz = 48000, total = hz * 12;
        for (int i = 0; i < total; ++i) {
            const double loud = std::array{.3, .03, .1}[static_cast<std::size_t>(i / hz % 3)] * (i % hz < hz * 3 / 4 ? 1 : .001);
            const auto value = static_cast<float>(loud * (static_cast<int>(random() % 20001) - 10000) / 10000);
            words.push_back(value);
            words.push_back(value);
        }
        AudioFixture spoken;
        spoken.codec = "pcm_f32le";
        spoken.samples = words;
        const fs::path talk = folder / "talk.wav";
        write(talk, spoken);
        const auto tenthsOf = [&](const std::vector<float>& samples) {
            LoudnessFilter ear(hz, 2);
            std::vector<double> tenths(samples.size() / 9600);
            for (std::size_t i = 0; i < tenths.size() * 4800; ++i) {
                const auto [l, r] = ear.next(samples.data() + i * 2);
                tenths[i / 4800] += (l + r) / 4800;
            }
            return tenths;
        };
        const auto before = tenthsOf(words);
        const double usual = std::round(*integratedLoudness(before) * 10) / 10;
        const auto level = [](const std::vector<double>& tenths, std::size_t second) { return 10 * std::log10(tenths[second * 10 + 4]); };
        CHECK(level(before, 3) - level(before, 4) > 19);
        for (const int percent : {50, 100}) {
            Edit e = edit(Rational{25}, hz, Rational{12});
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 300}, Rational{0}, Rational{1}, false, {}, {Rational{1}, 0, 0, 0, Rational{0}, 0, Rational(percent, 100), Rational(std::llround(usual * 10), 10)}}}));
            std::vector<float> heard;
            Mixer m = mixer(e, talk);
            for (int at = 0; at < total; at += hz) {
                const auto part = m.read(at, hz);
                CHECK(part);
                heard.insert(heard.end(), part->begin(), part->end());
            }
            const auto after = tenthsOf(heard);
            const double real = *integratedLoudness(after), guess = *integratedLoudness(leveledTenths(before, percent / 100., usual));
            std::printf("Even level %d %%: loud and quiet words %.1f dB apart instead of %.1f, pauses %+.1f dB, loudness %.1f LUFS, shown as %.1f\n", percent,
                        level(after, 3) - level(after, 4), level(before, 3) - level(before, 4), 10 * std::log10(after[58] / before[58]), real, guess);
            // The quiet word is so far away that it gains the most, 12 dB, and the loud one
            // loses what it is above the usual level.
            const double apart = level(before, 3) - level(before, 4) - (12 + level(before, 3) - .691 - usual) * percent / 100;
            CHECK(std::abs(level(after, 3) - level(after, 4) - apart) < 1 && std::abs(real - guess) < .5);
            // A pause is not raised more than the word before it.
            const auto gain = [&](std::size_t tenth) { return 10 * std::log10(after[tenth] / before[tenth]); };
            for (std::size_t word = 0; word < 11; ++word)
                for (const std::size_t pause : {8u, 9u}) CHECK(gain(word * 10 + pause) < std::max(gain(word * 10 + 4), gain(word * 10 + 14)) + .5);
        }
    }

    { // However it is read, and across a cut that changes nothing. Also at another speed and backwards.
        for (const auto& [speed, reversed] : {std::pair{Rational{1}, false}, {Rational(11, 10), false}, {Rational{1}, true}}) {
            const Levels cut{Rational{1}, 0, 0, 0, Rational{0}, 80, Rational(1, 2), Rational{-25}};
            Edit e = edit(Rational{25}, 48000);
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 40}, Rational{0}, speed, reversed, {}, cut}}));
            Mixer m = mixer(e, file);
            const auto all = m.read(0, 76800);
            CHECK(all);
            for (int i = 0; i < 60; ++i) {
                const auto at = static_cast<std::int64_t>(random() % 70000);
                const int count = static_cast<int>(1 + random() % 5000);
                const auto part = m.read(at, count);
                CHECK(part && std::equal(part->begin(), part->end(), all->begin() + at * 2));
            }
            // A read that was stopped leaves no wrong levels behind.
            Mixer stopped = mixer(e, file);
            std::stop_source stop;
            stop.request_stop();
            CHECK(stopped.read(0, 960) && !stopped.read(48000, 960, stop.get_token()));
            const auto again = stopped.read(48000, 9600);
            CHECK(again && std::equal(again->begin(), again->end(), all->begin() + 48000 * 2));
            // Levels that were measured behind another low cut are not used again.
            CHECK(e.apply(SetLowCut{{e.session.snapshot()->tracks[0]->clips[0].id}, 500}));
            m.load(e.session.snapshot(), {{e.asset, file}});
            CHECK(*m.read(0, 76800) == *mixer(e, file).read(0, 76800) && e.session.undo(e.session.revision()));
            CHECK(e.apply(SplitClip{e.session.snapshot()->tracks[0]->clips[0].id, 17}));
            CHECK(e.session.snapshot()->tracks[0]->clips.size() == 2 && *mixer(e, file).read(0, 76800) == *all);
        }
        Edit e = edit(Rational{25}, 48000);
        for (const auto& [below, even] : {std::pair{0, 0}, {80, 0}, {80, 1}}) {
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 50}, Rational{0}, Rational{1}, false, {}, {Rational{1}, 0, 0, 0, Rational{0}, below, Rational{even}, Rational{-20 * even}}}}));
            Mixer m = mixer(e, file);
            const auto start = std::chrono::steady_clock::now();
            for (int at = 0; at < 96000; at += 960) CHECK(m.read(at, 960));
            std::printf("2 s of sound in parts of 20 ms, low cut at %d Hz, even level %d: %.1f ms\n", below, even, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            CHECK(e.session.undo(e.session.revision()));
        }
    }

    { // Another speed with the same pitch.
        // Ten seconds of a voice-like sound, 125 Hz with overtones in words, and a tick in each pause.
        AudioFixture talk, pure;
        talk.codec = pure.codec = "pcm_f32le";
        for (int i = 0; i < 480000; ++i) {
            const double at = i / 48000., inside = std::fmod(at, 1.);
            double value = 0;
            if (inside < .7) {
                for (int k = 1; k <= 8; ++k) value += tone(at, 125 * k) / k;
                value *= .4 * std::min({1., inside / .05, (.7 - inside) / .05});
            }
            if (i % 48000 >= 40800 && i % 48000 < 40848) value = .8;
            for (int c = 0; c < 2; ++c) talk.samples.push_back(static_cast<float>(c ? value / 2 : value));
            for (int c = 0; c < 2; ++c) pure.samples.push_back(static_cast<float>(tone(at, 440)));
        }
        const fs::path voice = folder / "pitch.wav", steady = folder / "steady.wav";
        write(voice, talk);
        write(steady, pure);
        const auto strength = [](const std::vector<float>& sound, std::size_t from, std::size_t count, double hz) {
            double a = 0, b = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const double turn = 2 * std::numbers::pi * hz * static_cast<double>(i) / 48000;
                a += static_cast<double>(sound[(from + i) * 2]) * std::cos(turn);
                b += static_cast<double>(sound[(from + i) * 2]) * std::sin(turn);
            }
            return 2 * std::hypot(a, b) / static_cast<double>(count);
        };
        for (const auto& [speed, reversed, effects] : {std::tuple{Rational{2}, false, false}, {Rational(5, 4), false, true}, {Rational(1, 2), false, false}, {Rational(3, 2), true, false}}) {
            Edit e = edit(Rational{25}, 48000, Rational{10});
            const std::int64_t frames = floor(Rational{250} / speed);
            Clip clip{{}, {}, e.asset, {0, frames}, Rational{0}, speed, reversed};
            clip.levels.keepPitch = true;
            CHECK(e.apply(InsertClip{e.track, clip}));
            const auto listen = [&](const fs::path& path, int count) {
                Mixer m = mixer(e, path);
                std::vector<float> all;
                for (std::int64_t at = 0; at < frames * 1920; at += count) {
                    const auto part = m.read(at, static_cast<int>(std::min<std::int64_t>(count, frames * 1920 - at)));
                    CHECK(part);
                    all.insert(all.end(), part->begin(), part->end());
                }
                return all;
            };
            const double factor = static_cast<double>(speed.num()) / static_cast<double>(speed.den());
            const auto flat = listen(steady, 48000);
            // The tone stays where it was and as loud, also over the seams.
            double weakest = 1, strongest = 0;
            for (std::size_t at = 4800; at + 9600 < flat.size() / 2; at += 2400) {
                const double part = strength(flat, at, 4800, 440);
                weakest = std::min(weakest, part);
                strongest = std::max(strongest, part);
                CHECK(strength(flat, at, 4800, 440 * factor) < .05);
            }
            // The ticks are where the speed puts them.
            const auto spoken = listen(voice, 48000);
            double latest = 0;
            for (int second = 0; second < 10; ++second) {
                const double place = (second + .8505) / factor, want = reversed ? static_cast<double>(frames) / 25 - place : place;
                const auto from = static_cast<std::size_t>((want - .03) * 48000);
                std::size_t loudest = from;
                for (std::size_t i = from; i < from + 2880 && i < spoken.size() / 2; ++i)
                    if (std::abs(spoken[i * 2]) > std::abs(spoken[loudest * 2])) loudest = i;
                CHECK(std::abs(spoken[loudest * 2]) > .3f);
                latest = std::max(latest, std::abs(static_cast<double>(loudest) / 48000 - want));
            }
            std::printf("Speed %.2f with the same pitch: a tone of .5 stays between %.3f and %.3f, ticks are off by at most %.1f ms\n", factor, weakest, strongest, latest * 1000);
            CHECK(weakest > .45 && strongest < .51 && latest < .021);
            for (std::size_t i = 0; i < spoken.size(); i += 2) CHECK(std::abs(spoken[i] - 2 * spoken[i + 1]) < 1e-5f); // both sides move together
            // However it is read, with effects, after a stop and across a cut.
            if (effects) CHECK(e.apply(SetLowCut{{e.session.snapshot()->tracks[0]->clips[0].id}, 80}) && e.apply(SetEven{{e.session.snapshot()->tracks[0]->clips[0].id}, Rational(1, 2), Rational{-20}}));
            const auto all = listen(voice, 48000);
            CHECK((all != spoken) == effects && listen(voice, 960) == all);
            Mixer m = mixer(e, voice);
            std::stop_source stop;
            stop.request_stop();
            for (int i = 0; i < 40; ++i) {
                const auto at = static_cast<std::int64_t>(random() % static_cast<unsigned>(frames * 1920 - 5000));
                const int count = static_cast<int>(1 + random() % 5000);
                if (i % 4 == 0) CHECK(!m.read(at, count, stop.get_token()));
                const auto part = m.read(at, count);
                CHECK(part && std::equal(part->begin(), part->end(), all.begin() + at * 2));
            }
            // An open mixer notices another effect and another speed.
            for (const Command& change : {Command{SetLowCut{{e.session.snapshot()->tracks[0]->clips[0].id}, 300}}, Command{SpeedClip{e.session.snapshot()->tracks[0]->clips[0].id, speed * Rational(11, 10), reversed}}}) {
                CHECK(m.read(0, 48000) && e.apply(change));
                m.load(e.session.snapshot(), {{e.asset, voice}});
                CHECK(*m.read(0, 48000) == *mixer(e, voice).read(0, 48000) && e.session.undo(e.session.revision()));
                m.load(e.session.snapshot(), {{e.asset, voice}});
            }
            CHECK(e.apply(SplitClip{e.session.snapshot()->tracks[0]->clips[0].id, 37}) && listen(voice, 48000) == all);
            const auto start = std::chrono::steady_clock::now();
            double longest = 0;
            Mixer timed = mixer(e, voice);
            for (int at = 0; at < 96000; at += 960) {
                const auto before = std::chrono::steady_clock::now();
                CHECK(timed.read(at, 960));
                longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count());
            }
            std::printf("2 s in parts of 20 ms: %.1f ms, the longest part %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), longest);
        }
    }

    { // A speed that changes evenly. The pitch follows it, and each sample is the one of its moment.
        AudioFixture ticks, pure;
        ticks.codec = pure.codec = "pcm_f32le";
        for (int i = 0; i < 480000; ++i)
            for (int c = 0; c < 2; ++c) {
                pure.samples.push_back(static_cast<float>(tone(i / 48000., 440)));
                ticks.samples.push_back(static_cast<float>(i % 48000 >= 40800 && i % 48000 < 40848 ? .8 : tone(i / 48000., 440) / 5));
            }
        const fs::path steady = folder / "ramp.wav", ticking = folder / "ticks.wav";
        write(steady, pure);
        write(ticking, ticks);
        for (const auto& [from, to, reversed] : {std::tuple{Rational{1}, Rational(1, 2), false}, {Rational(1, 2), Rational{2}, false}, {Rational{2}, Rational(1, 2), true}, {Rational(1, 10), Rational{2}, false}}) {
            Edit e = edit(Rational{25}, 48000, Rational{10});
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {3, 203}, Rational{1}, Rational{1}, reversed}}));
            const ClipId id = e.session.snapshot()->tracks[0]->clips[0].id;
            CHECK(e.apply(RampClip{id, from, to, false}));
            const Clip clip = e.session.snapshot()->tracks[0]->clips[0];
            const std::int64_t first = 3 * 1920, last = clip.frames.end * 1920;
            const auto listen = [&](const fs::path& path, int count) {
                Mixer m = mixer(e, path);
                std::vector<float> all;
                for (std::int64_t at = 0; at < last; at += count) {
                    const auto part = m.read(at, static_cast<int>(std::min<std::int64_t>(count, last - at)));
                    CHECK(part);
                    all.insert(all.end(), part->begin(), part->end());
                }
                return all;
            };
            const double seconds = static_cast<double>(last - first) / 48000, slow = static_cast<double>(from.num()) / static_cast<double>(from.den()), fast = static_cast<double>(to.num()) / static_cast<double>(to.den());
            const auto gone = [&](double time) { return time * (slow + (fast - slow) * time / seconds / 2); }; // in the file since the start of the clip
            const auto all = listen(steady, 48000);
            double worst = 0;
            for (std::int64_t n = first; n < last; ++n) {
                const double inside = static_cast<double>(n + (reversed ? 1 : 0) - first) / 48000;
                const double want = tone(reversed ? 9 - gone(inside) : 1 + gone(inside), 440) * edge(n - first, last - 1 - n);
                worst = std::max(worst, std::abs(static_cast<double>(all[static_cast<std::size_t>(n * 2)]) - want));
            }
            std::printf("Speed from %.2f to %.2f: samples are off by at most %.6f\n", slow, fast, worst);
            CHECK(worst < 1e-3);
            // However it is read, and across cuts, which nobody hears.
            CHECK(listen(steady, 960) == all);
            const auto close = [](const std::vector<float>& one, const std::vector<float>& other, float most) {
                CHECK(one.size() == other.size());
                for (std::size_t i = 0; i < one.size(); ++i)
                    if (std::abs(one[i] - other[i]) > most) return false;
                return true;
            };
            CHECK(e.apply(SplitClip{id, 40}) && e.apply(SplitClip{id, 17}) && close(listen(steady, 48000), all, 1e-5f));
            CHECK(e.session.undo(e.session.revision()) && e.session.undo(e.session.revision()));
            // What goes on at another speed from the same place is not a cut either.
            Clip beyond = clip;
            beyond.id = {};
            beyond.ramp = Rational{0};
            beyond.speed = to * Rational(5, 4);
            beyond.frames = {clip.frames.end, clip.frames.end + 10};
            if (!reversed) beyond.sourceIn = clip.sourceIn + sourceSpan(*e.session.snapshot(), clip, clip.frames.end - clip.frames.start);
            else beyond.sourceIn = clip.sourceIn - Rational{10} / Rational{25} * beyond.speed;
            CHECK(e.apply(InsertClip{e.track, beyond}));
            const auto joined = *mixer(e, steady).read(last - 480, 960);
            for (int n = 0; n < 960; ++n) {
                const double past = (n - 480 + (reversed ? 1 : 0)) / 48000., begun = seconds + std::min(0., past);
                const double at = gone(begun) + std::max(0., past) * fast * 1.25;
                CHECK(std::abs(static_cast<double>(joined[static_cast<std::size_t>(n * 2)]) - tone(reversed ? 9 - at : 1 + at, 440)) < 1e-3);
            }
            CHECK(e.session.undo(e.session.revision()));
            // With the pitch kept, the tone stays where it was, and the ticks are where the speed puts them.
            CHECK(e.apply(RampClip{id, from, to, true}));
            const auto kept = listen(steady, 48000), ticked = listen(ticking, 48000);
            const auto strength = [&](std::size_t at) {
                double a = 0, b = 0;
                for (std::size_t i = 0; i < 4800; ++i) {
                    const double turn = 2 * std::numbers::pi * 440 * static_cast<double>(i) / 48000;
                    a += static_cast<double>(kept[(at + i) * 2]) * std::cos(turn);
                    b += static_cast<double>(kept[(at + i) * 2]) * std::sin(turn);
                }
                return 2 * std::hypot(a, b) / 4800;
            };
            double weakest = 1, latest = 0;
            for (std::size_t at = static_cast<std::size_t>(first) + 4800; at + 9600 < static_cast<std::size_t>(last); at += 2400) weakest = std::min(weakest, strength(at));
            for (int second = 1; second < 9; ++second) {
                const double file_ = second + .8505, since = reversed ? 9 - file_ : file_ - 1;
                double low = 0, high = seconds;
                for (int i = 0; i < 60; ++i) (gone((low + high) / 2) < since ? low : high) = (low + high) / 2;
                // Above that, a tick of 1 ms can fall between two pieces, as at any such speed.
                if (slow + (fast - slow) * low / seconds > 1.5) continue;
                // A piece of 40 ms and its search of 10 ms cover more of a very slow result.
                const double sure = std::min(1., 2 * (slow + (fast - slow) * low / seconds)), reach = .03 / sure;
                const auto begin = static_cast<std::size_t>(std::max(0., (low - reach) * 48000) + static_cast<double>(first));
                std::size_t loudest = begin;
                for (std::size_t i = begin; i < begin + static_cast<std::size_t>(2 * reach * 48000) && i < ticked.size() / 2; ++i)
                    if (std::abs(ticked[i * 2]) > std::abs(ticked[loudest * 2])) loudest = i;
                CHECK(std::abs(ticked[loudest * 2]) > .3f);
                latest = std::max(latest, std::abs(static_cast<double>(loudest - static_cast<std::size_t>(first)) / 48000 - low) * sure);
            }
            std::printf("With the same pitch: a tone of .5 stays above %.3f, ticks are off by at most %.1f ms\n", weakest, latest * 1000);
            CHECK(weakest > .42 && latest < .021);
            CHECK(listen(ticking, 960) == ticked);
            CHECK(e.apply(SplitClip{id, 40}) && close(listen(ticking, 48000), ticked, 1e-5f));
        }
    }

    { // Every sample follows the line of its moment in the file.
        for (const auto& [speed, reversed] : {std::pair{Rational{1}, false}, std::pair{Rational{2}, false}, std::pair{Rational(3, 2), true}}) {
            Edit e = edit(Rational{25}, 48000);
            Clip clip{{}, {}, e.asset, {3, 23}, Rational(1, 10), speed, reversed};
            CHECK(e.apply(InsertClip{e.track, clip}));
            const auto flat = mixer(e, file).read(0, 48000);
            CHECK(e.session.undo(e.session.revision()));
            clip.levels.line = {{Rational(3, 10), Rational(1, 5)}, {Rational(1, 2), Rational(3, 2)}, {Rational(7, 10), Rational{0}}};
            CHECK(e.apply(InsertClip{e.track, clip}));
            Mixer m = mixer(e, file);
            std::vector<float> lined;
            for (int at = 0; at < 48000; at += 4800) {
                const auto part = m.read(at, 4800);
                CHECK(part);
                lined.insert(lined.end(), part->begin(), part->end());
            }
            const double fast = static_cast<double>(speed.num()) / static_cast<double>(speed.den());
            for (int i = 3 * 1920; i < 23 * 1920; ++i) {
                const double played = (reversed ? 23 * 1920 - i : i - 3 * 1920) / 48000. * fast + .1;
                const double factor = played < .3 ? .2 : played < .5 ? .2 + (played - .3) * 6.5 : played < .7 ? 1.5 - (played - .5) * 7.5 : 0;
                for (const int c : {0, 1})
                    CHECK(std::abs(static_cast<double>(lined[static_cast<std::size_t>(i * 2 + c)]) - factor * static_cast<double>((*flat)[static_cast<std::size_t>(i * 2 + c)])) < 1e-5);
            }
        }
    }

    { // Music goes down before a voice and comes back after it, but not in a short pause.
        for (const int hz : {48000, 44100}) {
            AudioFixture song, talk;
            song.codec = talk.codec = "pcm_f32le";
            for (int i = 0; i < 14 * 48000; ++i) {
                const double at = i / 48000.;
                const bool says = (at >= 5 && at < 6) || (at >= 7 && at < 8);
                for (int c = 0; c < 2; ++c) song.samples.push_back(static_cast<float>(.2 * tone(at, 1000)));
                talk.samples.push_back(static_cast<float>((says ? .3 : .002) * tone(at, 300))); // and the noise of a room
                talk.samples.push_back(0); // the right side has only the music
            }
            const fs::path music = folder / "song.wav", voice = folder / "voice.wav";
            write(music, song);
            write(voice, talk);
            Edit e = edit(Rational{25}, hz, Rational{14});
            const AssetId words = *e.session.addAsset({Rational{0}, Rational{14}});
            const TrackId second = e.session.addTrack(TrackKind::Audio);
            const auto play = [&](std::int64_t under) {
                Clip clip{{}, {}, e.asset, {0, 350}, Rational{0}, Rational{1}, false};
                clip.levels.under = under;
                CHECK(e.apply(InsertClip{e.track, clip}));
            };
            const auto listen = [&](int count) {
                Mixer m;
                m.load(e.session.snapshot(), {{e.asset, music}, {words, voice}});
                std::vector<float> all;
                for (int at = 0; at < 14 * hz; at += count) {
                    const auto part = m.read(at, std::min(count, 14 * hz - at));
                    CHECK(part);
                    all.insert(all.end(), part->begin(), part->end());
                }
                return all;
            };
            CHECK(e.apply(InsertClip{second, {{}, {}, words, {0, 350}, Rational{0}, Rational{1}, false}}));
            play(0);
            const auto plain = listen(hz);
            CHECK(e.session.undo(e.session.revision()));
            play(12);
            const auto low = listen(hz);
            // By how much the right side is lower, in dB over a hundredth of a second.
            const auto lower = [&](const std::vector<float>& sound, double seconds) {
                double before = 0, after = 0;
                const auto from = static_cast<std::size_t>(std::llround(seconds * hz));
                for (std::size_t i = from; i < from + static_cast<std::size_t>(hz / 100); ++i) {
                    before += static_cast<double>(plain[i * 2 + 1]) * static_cast<double>(plain[i * 2 + 1]);
                    after += static_cast<double>(sound[i * 2 + 1]) * static_cast<double>(sound[i * 2 + 1]);
                }
                return 10 * std::log10(before / after);
            };
            for (const double at : {0., 2., 4.1, 9.3, 12., 13.9}) CHECK(std::abs(lower(low, at)) < .001);
            for (double at = 4.8; at < 8.6; at += .05) CHECK(std::abs(lower(low, at) - 12) < .001);
            CHECK(lower(low, 4.45) > 2 && lower(low, 4.55) < 10 && lower(low, 4.45) < lower(low, 4.55));
            // Never a step, which would click.
            for (double at = 0; at < 13.9; at += .01) CHECK(std::abs(lower(low, at + .01) - lower(low, at)) < 1);
            // What is said stays as it is.
            for (std::size_t i = 0; i < low.size(); i += 2) {
                const double said = static_cast<double>(low[i]) - static_cast<double>(low[i + 1]);
                CHECK(std::abs(said - (static_cast<double>(plain[i]) - static_cast<double>(plain[i + 1]))) < 1e-6);
            }
            // However it is read, also after a jump and after a read that was stopped.
            CHECK(listen(960) == low);
            Mixer m;
            m.load(e.session.snapshot(), {{e.asset, music}, {words, voice}});
            std::stop_source stop;
            stop.request_stop();
            for (int i = 0; i < 60; ++i) {
                const auto at = static_cast<std::int64_t>(random() % static_cast<unsigned>(13 * hz));
                const int count = static_cast<int>(1 + random() % 5000);
                if (i % 5 == 0) CHECK(!m.read(at, count, stop.get_token()));
                const auto part = m.read(at, count);
                CHECK(part && std::equal(part->begin(), part->end(), low.begin() + at * 2));
            }
            if (hz == 48000) {
                const auto start = std::chrono::steady_clock::now();
                CHECK(m.read(6 * hz, 960));
                const auto begun = std::chrono::steady_clock::now();
                for (int at = 0; at < 2 * hz; at += 960) CHECK(m.read(6 * hz + at, 960));
                std::printf("Music under a voice: %.1f ms for the first 20 ms after a jump, %.1f ms for 2 s\n", std::chrono::duration<double, std::milli>(begun - start).count(),
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
            }
            // A voice that is not heard lowers nothing, and neither does other music.
            CHECK(e.session.setState(second, {.muted = true}));
            const auto alone = listen(hz);
            CHECK(std::abs(lower(alone, 5.5)) < .001);
            CHECK(m.read(5 * hz, hz)); // the same mixer notices the edit
            m.load(e.session.snapshot(), {{e.asset, music}, {words, voice}});
            const auto edited = m.read(5 * hz + hz / 2, hz);
            CHECK(edited && std::equal(edited->begin(), edited->end(), alone.begin() + (5 * hz + hz / 2) * 2));
            CHECK(e.session.setState(second, {}) && e.apply(SetUnder{{e.session.snapshot()->tracks[1]->clips[0].id}, 12}));
            CHECK(std::abs(lower(listen(hz), 5.5)) < .001);
        }
    }

    { // A sound in a room, a hall or with an echo.
        for (const int hz : {48000, 44100}) {
            // A click of one sample at 1 s, and one at 3 s on the left only.
            AudioFixture clicks;
            clicks.codec = "pcm_f32le";
            clicks.rate = hz;
            clicks.samples.resize(static_cast<std::size_t>(hz) * 12);
            const auto second = static_cast<std::size_t>(hz);
            clicks.samples[2 * second] = clicks.samples[2 * second + 1] = .5f;
            clicks.samples[6 * second] = .5f;
            const fs::path clicked = folder / "clicks.wav";
            write(clicked, clicks);
            for (const Room room : {Room::Small, Room::Hall, Room::Echo}) {
                Edit e = edit(Rational{25}, hz, Rational{6});
                Clip clip{{}, {}, e.asset, {0, 26}, Rational{0}, Rational{1}, false};
                clip.levels.space = {room, 50};
                CHECK(e.apply(InsertClip{e.track, clip}));
                const TrackId other = e.session.addTrack(TrackKind::Audio);
                CHECK(e.apply(InsertClip{other, {{}, {}, e.asset, {0, 150}, Rational{0}, Rational{1}, false}}));
                const auto listen = [&](int count) {
                    Mixer m = mixer(e, clicked);
                    std::vector<float> all;
                    for (int at = 0; at < 6 * hz; at += count) {
                        const auto part = m.read(at, std::min(count, 6 * hz - at));
                        CHECK(part);
                        all.insert(all.end(), part->begin(), part->end());
                    }
                    return all;
                };
                const auto sound = listen(hz);
                CHECK(listen(1777) == sound);
                // The power that comes back, from the start of a click.
                const auto power = [&](const std::vector<float>& from, double start, double stop, std::size_t side) {
                    double all = 0;
                    for (auto i = static_cast<std::size_t>(start * hz); i < static_cast<std::size_t>(stop * hz); ++i) all += static_cast<double>(from[i * 2 + side]) * static_cast<double>(from[i * 2 + side]);
                    return all;
                };
                const double lasts = room == Room::Small ? .31 : 1.51;
                for (const std::size_t side : {0U, 1U}) {
                    CHECK(power(sound, 0, 1, side) == 0 && std::abs(static_cast<double>(sound[2 * second + side]) - 1) < 1e-6); // the click itself, on both tracks
                    // It sounds on after the clip, which ends 40 ms behind the click, and then ends.
                    CHECK(power(sound, 1.05, 1 + lasts, side) > 0 && power(sound, 1 + lasts, 3, side) == 0);
                    CHECK(power(sound, 3.001, 6, side) == 0); // the other track is not in the room
                }
                const double back = power(sound, 1.0001, 3, 0) / .25; // half of the click, squared
                if (room == Room::Echo) {
                    for (int k = 1; k <= 5; ++k) {
                        double sum = 0; // a dull repeat is as loud, but longer
                        const auto at = second + second * 3 * static_cast<std::size_t>(k) / 10;
                        for (std::size_t i = at; i < at + 8; ++i) sum += static_cast<double>(sound[i * 2]);
                        CHECK(std::abs(sum - .25 * std::pow(.5, k)) < 1e-6);
                    }
                } else {
                    CHECK(back > .1 && back < .25); // at most a quarter at 50, less what is dull
                    CHECK(power(sound, 1.0001, 1 + lasts / 4, 0) > 20 * power(sound, 1 + lasts / 2, 1 + lasts, 0));
                    // 60 dB lower at the end, so 15 dB from each quarter to the next, and a little more as it gets duller.
                    const auto quarter = [&](int i) { return power(sound, 1.0001 + lasts * i / 4, 1 + lasts * (i + 1) / 4, 0); };
                    for (const int i : {0, 1, 2}) CHECK(10 * std::log10(quarter(i) / quarter(i + 1)) > 13 && 10 * std::log10(quarter(i) / quarter(i + 1)) < 24);
                    double both = 0; // the two sides differ, which makes it wide
                    for (std::size_t i = second + 1; i < 3 * second; ++i) both += static_cast<double>(sound[i * 2]) * static_cast<double>(sound[i * 2 + 1]);
                    CHECK(std::abs(both) / .25 < back / 4);
                }
                // However it is read, and twice the amount gives twice as much.
                Mixer m = mixer(e, clicked);
                for (int i = 0; i < 30; ++i) {
                    const auto at = static_cast<std::int64_t>(random() % static_cast<unsigned>(5 * hz));
                    const int count = static_cast<int>(1 + random() % 5000);
                    const auto part = m.read(at, count);
                    CHECK(part && std::equal(part->begin(), part->end(), sound.begin() + at * 2));
                }
                const ClipId inside = e.session.snapshot()->tracks[0]->clips[0].id;
                CHECK(e.apply(SetSpace{{inside}, {room, 100}}));
                const auto more = listen(hz);
                CHECK(std::abs(power(more, 1.0001, 3, 0) / .25 / back - 4) < 1e-3);
                // Without the click, nothing comes back from it.
                CHECK(e.apply(TrimTail{inside, -1}));
                CHECK(power(listen(hz), 1.0001, 3, 0) == 0);
                CHECK(m.read(hz + hz / 10, 960)); // the same mixer notices the edit
                m.load(e.session.snapshot(), {{e.asset, clicked}});
                const auto edited = m.read(hz + hz / 10 + 960, 960);
                CHECK(edited && std::ranges::all_of(*edited, [](float value) { return value == 0; }));
                m = mixer(e, clicked);
                CHECK(e.session.undo(e.session.revision()));
                // One place for each track, and one that goes under the other in its place.
                const ClipId dry = e.session.snapshot()->tracks[1]->clips[0].id;
                CHECK(e.apply(SetSpace{{dry}, {Room::Echo, 80}}));
                const auto two = listen(hz);
                CHECK(e.apply(SetSpace{{inside}, {}}));
                const auto other_ = listen(hz);
                CHECK(e.apply(SetSpace{{dry}, {}}));
                const auto none = listen(hz);
                for (std::size_t i = 0; i < two.size(); ++i) CHECK(std::abs((two[i] - none[i]) - (more[i] - none[i]) - (other_[i] - none[i])) < 1e-6f);
                for (int i = 0; i < 3; ++i) CHECK(e.session.undo(e.session.revision()));
                CHECK(e.apply(SetSpace{{dry}, {Room::Echo, 100}}) && e.apply(SetUnder{{inside}, 12}));
                const auto both = listen(hz);
                CHECK(listen(1777) == both);
                CHECK(power(both, 3.29, 3.31, 0) > .06 && power(both, 3.29, 3.31, 1) == 0); // the left click stays left
                CHECK(e.apply(SetSpace{{dry}, {}}));
                const auto low = listen(hz);
                CHECK(listen(1777) == low);
                CHECK(std::abs(10 * std::log10(power(more, 1.0001, 3, 0) / power(low, 1.0001, 3, 0)) - 12) < .1);
                if (hz == 48000) {
                    CHECK(e.session.undo(e.session.revision()));
                    Mixer fast = mixer(e, clicked);
                    CHECK(fast.read(0, 960));
                    const auto start = std::chrono::steady_clock::now();
                    CHECK(fast.read(4 * hz, 960));
                    const auto begun = std::chrono::steady_clock::now();
                    for (int at = 960; at < hz; at += 960) CHECK(fast.read(4 * hz + at, 960));
                    std::printf("Space %d and an echo: %.1f ms for the first 20 ms after a jump, %.1f ms for 1 s\n", static_cast<int>(room), std::chrono::duration<double, std::milli>(begun - start).count(),
                                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
                }
            }
        }
    }

    { // A crossfade between two places of one file, forward and backward, however it is read.
        for (const bool reversed : {false, true}) {
            Edit e = edit(Rational{25}, 48000);
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 10}, Rational{1, 2}, Rational{1}, reversed}}));
            CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {10, 25}, Rational{1}, Rational{1}, false, {}, {Rational{1}, 0, 0, 5}}}));
            Mixer m = mixer(e, file);
            const auto all = m.read(0, 48000);
            CHECK(all && m.reduction() == 1);
            for (int n = 0; n < 48000; ++n)
                for (int c = 0; c < 2; ++c) {
                    const double share = std::clamp((n - 19200) / 9600., 0., 1.) * std::numbers::pi / 2;
                    const double first = n < 28800 ? static_cast<double>(source(reversed ? 24000 + 19199 - n : 24000 + n, c)) : 0;
                    const double second = n >= 19200 ? static_cast<double>(source(48000 + n - 19200, c)) : 0;
                    CHECK(std::abs(static_cast<double>((*all)[static_cast<std::size_t>(n * 2 + c)]) - (edge(n, never) * first * std::cos(share) + edge(never, 47999 - n) * second * std::sin(share))) < 1e-6);
                }
            std::vector<float> pieces;
            for (int at = 0; at < 48000; at += 1024) {
                const auto piece = m.read(at, std::min(1024, 48000 - at));
                CHECK(piece);
                pieces.insert(pieces.end(), piece->begin(), piece->end());
            }
            CHECK(pieces == *all);

            // Both places are open before playback begins, because opening a long file takes a while.
            int openings = 0;
            Mixer counted([&](const fs::path& path, int stream, std::stop_token stop) -> Result<std::unique_ptr<SoundSource>> {
                ++openings;
                auto reader = AudioReader::open(path, stream, stop);
                if (!reader) return reader.error();
                return std::unique_ptr<SoundSource>(std::make_unique<SoundOf<AudioReader>>(std::move(reader).value()));
            });
            for (const int start : {0, 25000}) { // also from the middle of the crossfade
                counted.load(e.session.snapshot(), {{e.asset, file}});
                counted.prepare(start);
                CHECK(openings == 2);
                std::vector<float> played;
                for (int at = start; at < 48000; at += 1024) {
                    const auto piece = counted.read(at, std::min(1024, 48000 - at));
                    CHECK(piece);
                    played.insert(played.end(), piece->begin(), piece->end());
                }
                CHECK(openings == 2 && std::equal(played.begin(), played.end(), all->begin() + start * 2, all->end()));
            }
        }
    }

    { // Too loud: lowered smoothly, never above full scale, and exact elsewhere.
        Edit e = edit(Rational{25}, 48000);
        const TrackId other = e.session.addTrack(TrackKind::Audio);
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 50}, Rational{0}, Rational{1}, false}}));
        CHECK(e.apply(InsertClip{other, {{}, {}, e.asset, {20, 25}, Rational{0}, Rational{1}, false, {}, {Rational{4}, 0, 0}}}));
        Mixer m = mixer(e, sine);
        const auto all = m.read(0, 96000);
        CHECK(all && m.reduction() < .45 && m.reduction() > .39);
        const int from = 20 * 1920, to = 25 * 1920;
        double loudest = 0, last = 1;
        for (int n = 0; n < 96000; ++n) {
            const auto at = static_cast<std::size_t>(n * 2);
            const bool both = n >= from && n < to;
            double gain = 1;
            for (std::size_t c = 0; c < 2; ++c) {
                const double sum = static_cast<double>(wave.samples[at + c]) +
                                   (both ? edge(never, to - 1 - n) * 4 * static_cast<double>(wave.samples[static_cast<std::size_t>(n - from) * 2 + c]) : 0);
                const double got = static_cast<double>((*all)[at + c]);
                CHECK(std::abs(got) <= 1);
                loudest = std::max(loudest, std::abs(got));
                if (n < from - 960 || n >= to + 960) CHECK(got == sum);
                else if (std::abs(sum) > .3) gain = got / sum;
                else continue;
                CHECK(gain > .39 && gain <= 1 + 1e-6);
                // At most the slope of a 20 ms window, over the few samples between two loud ones.
                CHECK(std::abs(gain - last) < .02);
                last = gain;
            }
        }
        CHECK(loudest > .9); // not lower than needed
        std::vector<float> pieces;
        for (int at = 0; at < 96000; at += 1024) {
            const auto piece = m.read(at, std::min(1024, 96000 - at));
            CHECK(piece);
            pieces.insert(pieces.end(), piece->begin(), piece->end());
        }
        CHECK(pieces == *all);
        for (const int at : {from - 500, to + 300, from + 7, 0, from - 2000}) { // also backwards
            const auto piece = m.read(at, 700);
            CHECK(piece && std::equal(piece->begin(), piece->end(), all->begin() + at * 2));
        }
        CHECK(m.read(0, 1000) && m.reduction() == 1);
        // A gain counts before the limit: lower, there is nothing to limit.
        m.setGain(.125);
        const auto low = m.read(0, 96000);
        CHECK(low && m.reduction() == 1);
        for (int n = 0; n < 96000; ++n)
            for (std::size_t c = 0; c < 2; ++c) {
                const auto at = static_cast<std::size_t>(n) * 2 + c;
                const bool both = n >= from && n < to;
                const double soft = both ? edge(never, to - 1 - n) : 1;
                const float sum = wave.samples[at] + (both ? static_cast<float>(soft * 4 * static_cast<double>(wave.samples[at - static_cast<std::size_t>(from) * 2])) : 0);
                CHECK(std::abs((*low)[at] - sum / 8) <= (soft == 1 ? 0 : 1e-7f));
            }
        m.setGain(8);
        const auto high = m.read(0, 96000);
        CHECK(high && m.reduction() < .1 && std::ranges::all_of(*high, [](float v) { return std::abs(v) <= 1; }));
        m.setGain(1);
        CHECK(*m.read(0, 96000) == *all);
    }

    { // A cut inside a shot changes nothing, at a rate whose frames are not whole samples.
        Edit whole = edit(Rational{30000, 1001}, 48000), cut = edit(Rational{30000, 1001}, 48000);
        for (Edit* e : {&whole, &cut})
            CHECK(e->apply(InsertClip{e->track, {{}, {}, e->asset, {0, 50}, Rational{0}, Rational{1}, false}}));
        const ClipId clip = cut.session.snapshot()->tracks[0]->clips[0].id;
        CHECK(cut.apply(SplitClip{clip, 7}));
        CHECK(cut.session.snapshot()->tracks[0]->clips.size() == 2);
        CHECK(*mixer(whole, file).read(0, 60000) == *mixer(cut, file).read(0, 60000));
    }

    { // Which cuts are soft. The second clip starts at frame 10.
        const Rational tenth(1, 10), after = tenth + Rational(2, 5); // 10 frames of 40 ms
        const auto cut = [&](Clip first, Clip second) {
            Edit e = edit(Rational{25}, 48000);
            first.asset = second.asset = e.asset;
            CHECK(e.apply(InsertClip{e.track, first}) && e.apply(InsertClip{e.track, second}));
            const auto got = mixer(e, file).read(19200 - 300, 600);
            CHECK(got);
            std::string soft;
            for (const int side : {0, 1}) {
                // The fourth sample beside the cut keeps about 0.05 % of a soft edge.
                const std::int64_t n = side ? 19203 : 19196;
                const Clip& clip = side ? second : first;
                const std::int64_t from = static_cast<std::int64_t>(clip.sourceIn.num()) * 48000 / clip.sourceIn.den(), begin = clip.frames.start * 1920, end = clip.frames.end * 1920;
                const double raw = static_cast<double>(clip.levels.volume.num()) / static_cast<double>(clip.levels.volume.den()) * static_cast<double>(source(clip.reversed ? from + end - 1 - n : from + n - begin, 0));
                const double is = static_cast<double>((*got)[static_cast<std::size_t>(n - 19200 + 300) * 2]);
                CHECK(std::abs(raw) > .001);
                soft += std::abs(is) < .01 * std::abs(raw) ? 's' : std::abs(is - raw) < 1e-6 ? '-' : '?';
            }
            return soft;
        };
        const Clip first{{}, {}, {}, {0, 10}, tenth, Rational{1}, false}, next{{}, {}, {}, {10, 20}, after, Rational{1}, false};
        CHECK(cut(first, next) == "--");
        const auto with = [](Clip clip, const auto& change) {
            change(clip);
            return clip;
        };
        CHECK(cut(first, with(next, [&](Clip& c) { c.sourceIn = after + Rational(1, 25); })) == "ss"); // a part was cut out
        CHECK(cut(first, with(next, [&](Clip& c) { c.levels.volume = Rational(1, 2); })) == "ss"); // louder at once
        CHECK(cut(first, with(next, [&](Clip& c) { c.levels.fadeOut = 5; })) == "--" && cut(with(first, [&](Clip& c) { c.levels.fadeIn = 5; }), next) == "--");
        CHECK(cut(first, with(next, [&](Clip& c) { c.sourceIn = Rational{0}; })) == "s-"); // its file begins there
        CHECK(cut(with(first, [&](Clip& c) { c.sourceIn = Rational(8, 5); }), next) == "-s"); // and ends there
        CHECK(cut(with(first, [&](Clip& c) { c.reversed = true; }), next) == "ss");
        // Backwards, the part after a cut lies before it in the file.
        const auto back = [](Clip& c) { c.reversed = true; };
        CHECK(cut(with(with(first, back), [&](Clip& c) { c.sourceIn = after; }), with(with(next, back), [&](Clip& c) { c.sourceIn = tenth; })) == "--");
        CHECK(cut(with(with(first, back), [&](Clip& c) { c.sourceIn = Rational{0}; }), with(with(next, back), [&](Clip& c) { c.sourceIn = Rational(8, 5); })) == "--"); // both ends of the file
    }

    // Other rates and speeds: a tone stays a tone at the right frequency and time.
    struct Case {
        int hz;
        Rational speed;
        bool reversed;
    };
    for (const auto& [hz, speed, reversed] : {Case{44100, Rational{1}, false}, Case{96000, Rational{1}, false},
                                              Case{48000, Rational{3, 2}, false}, Case{44100, Rational{1, 3}, true}}) {
        Edit e = edit(Rational{25}, hz);
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 25}, Rational{1, 10}, speed, reversed}}));
        Mixer m = mixer(e, sine);
        const auto all = m.read(0, hz);
        CHECK(all);
        const double pace = static_cast<double>(speed.num()) / static_cast<double>(speed.den());
        double worst = 0;
        for (int n = 0; n < hz; ++n)
            for (int c = 0; c < 2; ++c) {
                const double into = static_cast<double>(reversed ? hz - 1 - n : n) / hz * pace;
                worst = std::max(worst, std::abs(static_cast<double>((*all)[static_cast<std::size_t>(n * 2 + c)]) -
                                                 edge(n, hz - 1 - n, hz) * tone(.1 + into, c ? 5000 : 1000)));
            }
        std::printf("%d Hz, speed %.2f: largest error %.1f dB\n", hz, pace, 20 * std::log10(worst / .5));
        CHECK(worst < .5e-4);
        // The way requests are cut leaves no trace.
        std::vector<float> pieces;
        for (int at = 0; at < hz; at += 777) {
            const auto piece = m.read(at, std::min(777, hz - at));
            CHECK(piece);
            pieces.insert(pieces.end(), piece->begin(), piece->end());
        }
        CHECK(pieces == *all);
    }

    { // Faster than the output can carry: removed, not folded back as another tone.
        Edit e = edit(Rational{25}, 48000);
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 4}, Rational{0}, Rational{10}, false}}));
        const auto got = mixer(e, sine).read(2000, 3000);
        CHECK(got);
        for (std::size_t i = 0; i < got->size(); i += 2)
            CHECK(std::abs((*got)[i] - static_cast<float>(tone(static_cast<double>(2000 + i / 2) / 4800., 1000))) < 1e-3f &&
                  std::abs((*got)[i + 1]) < 1e-3f);
    }

    { // Two tracks add up. A missing file is silent and named.
        Edit e = edit(Rational{25}, 48000);
        const TrackId other = e.session.addTrack(TrackKind::Audio);
        const AssetId lost = *e.session.addAsset({Rational{0}, Rational{2}});
        CHECK(e.apply(InsertClip{e.track, {{}, {}, e.asset, {0, 25}, Rational{0}, Rational{1}, false}}));
        CHECK(e.apply(InsertClip{other, {{}, {}, e.asset, {0, 25}, Rational{1}, Rational{1}, false}}));
        CHECK(e.apply(InsertClip{other, {{}, {}, lost, {25, 50}, Rational{0}, Rational{1}, false}}));
        Mixer m;
        CHECK(m.read(0, 10).error() == Error::InvalidArgument);
        m.load(e.session.snapshot(), {{e.asset, file}, {lost, folder / "none.wav"}});
        m.prepare(0);
        CHECK(m.failed() == std::set<fs::path>{folder / "none.wav"});
        const auto got = m.read(40000, 20000);
        CHECK(got);
        for (int i = 0; i < 40000; ++i) {
            const std::int64_t n = 40000 + i / 2;
            const double soft = n < 48000 ? edge(never, 47999 - n) : 1; // the other one ends with its file
            CHECK(near((*got)[static_cast<std::size_t>(i)], n >= 48000 ? 0 : soft == 1 ? static_cast<double>(source(n, i % 2) + source(n + 48000, i % 2)) : (soft * static_cast<double>(source(n, i % 2)) + static_cast<double>(source(n + 48000, i % 2))) / soft, soft));
        }
        CHECK(m.read(-1, 10).error() == Error::InvalidArgument);
        std::stop_source stop;
        stop.request_stop();
        CHECK(m.read(0, 10, stop.get_token()).error() == Error::Cancelled);
        CHECK(near((*m.read(300, 1))[0], static_cast<double>(source(300, 0) + source(48300, 0)), 1)); // the cancelled read left no silence behind
    }
    fs::remove_all(folder);
}
