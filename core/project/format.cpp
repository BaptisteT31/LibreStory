// SPDX-License-Identifier: GPL-3.0-only
#include "core/project/format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>
#include <utility>
#include <variant>

namespace librestory::format {
namespace {

struct Malformed : std::runtime_error {
    Malformed() : std::runtime_error("Malformed project text") {}
};

// The subset of JSON that the format uses. Fractional numbers are refused.
struct Json {
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;
    std::variant<std::nullptr_t, bool, std::int64_t, std::string, Array, Object> value;

    template <class T>
    const T& as() const {
        if (const T* found = std::get_if<T>(&value)) return *found;
        throw Malformed();
    }
    const Json& operator[](std::string_view key) const {
        for (const auto& [name, item] : as<Object>())
            if (name == key) return item;
        throw Malformed();
    }
    bool has(std::string_view key) const {
        const auto& items = as<Object>();
        return std::any_of(items.begin(), items.end(), [&](const auto& item) { return item.first == key; });
    }
    std::uint64_t id() const {
        const auto number = as<std::int64_t>();
        if (number < 0) throw Malformed();
        return static_cast<std::uint64_t>(number);
    }
    Rational rational() const {
        const auto& pair = as<Array>();
        if (pair.size() != 2 || pair[1].as<std::int64_t>() <= 0) throw Malformed();
        return {pair[0].as<std::int64_t>(), pair[1].as<std::int64_t>()};
    }
};

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    Json document() {
        Json result = value(0);
        if (peek() != '\0' || at_ != text_.size()) throw Malformed();
        return result;
    }

private:
    char peek() {
        while (at_ < text_.size() && std::string_view(" \t\r\n").find(text_[at_]) != std::string_view::npos) ++at_;
        return at_ < text_.size() ? text_[at_] : '\0';
    }
    bool take(char wanted) {
        if (peek() != wanted) return false;
        ++at_;
        return true;
    }
    void expect(char wanted) {
        if (!take(wanted)) throw Malformed();
    }
    Json word(std::string_view expected, Json result) {
        if (text_.substr(at_, expected.size()) != expected) throw Malformed();
        at_ += expected.size();
        return result;
    }
    // Only the escapes that quoted() writes.
    std::string string() {
        expect('"');
        std::string content;
        while (at_ < text_.size()) {
            const char c = text_[at_++];
            if (c == '"') return content;
            if (static_cast<unsigned char>(c) < 0x20) throw Malformed();
            if (c != '\\') {
                content += c;
                continue;
            }
            if (at_ == text_.size()) throw Malformed();
            const char escaped = text_[at_++];
            if (escaped == '"' || escaped == '\\') {
                content += escaped;
                continue;
            }
            unsigned code = 0;
            const auto digits = text_.substr(at_, 4);
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), code, 16);
            if (escaped != 'u' || digits.size() != 4 || error != std::errc{} || end != digits.data() + 4 || code >= 0x20)
                throw Malformed();
            content += static_cast<char>(code);
            at_ += 4;
        }
        throw Malformed();
    }
    Json number() {
        std::int64_t result = 0;
        const auto [end, error] = std::from_chars(text_.data() + at_, text_.data() + text_.size(), result);
        if (error != std::errc{}) throw Malformed();
        at_ = static_cast<std::size_t>(end - text_.data());
        return {result};
    }
    Json value(int depth) {
        if (depth > 16) throw Malformed();
        switch (peek()) {
        case '{': {
            ++at_;
            Json::Object object;
            if (take('}')) return {object};
            do {
                (void)peek();
                auto key = string();
                expect(':');
                for (const auto& [name, item] : object)
                    if (name == key) throw Malformed();
                object.emplace_back(std::move(key), value(depth + 1));
            } while (take(','));
            expect('}');
            return {std::move(object)};
        }
        case '[': {
            ++at_;
            Json::Array array;
            if (take(']')) return {array};
            do array.push_back(value(depth + 1));
            while (take(','));
            expect(']');
            return {std::move(array)};
        }
        case '"': return {string()};
        case 't': return word("true", {true});
        case 'f': return word("false", {false});
        case 'n': return word("null", {nullptr});
        default: return number();
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

std::string quoted(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
        const auto code = static_cast<unsigned char>(c);
        if (code < 0x20) {
            out += "\\u00";
            out += static_cast<char>('0' + (code >> 4));
            out += "0123456789abcdef"[code & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    return out + "\"";
}

std::string text(const Rational& value) {
    return "[" + std::to_string(value.num()) + "," + std::to_string(value.den()) + "]";
}

// Nothing for the default, which most clips keep.
std::string text(const Placement& place) {
    if (place == Placement{}) return {};
    return ",\"placement\":{\"x\":" + text(place.x) + ",\"y\":" + text(place.y) + ",\"scale\":" + text(place.scale) +
           ",\"left\":" + text(place.left) + ",\"top\":" + text(place.top) + ",\"right\":" + text(place.right) +
           ",\"bottom\":" + text(place.bottom) + ",\"opacity\":" + text(place.opacity) + (place.turn == Rational{0} ? "" : ",\"turn\":" + text(place.turn)) + "}";
}

constexpr std::array<std::string_view, 3> rooms{"small", "hall", "echo"};

std::string text(const Levels& levels) {
    if (levels == Levels{}) return {};
    std::string line;
    for (const VolumePoint& point : levels.line)
        line += (line.empty() ? ",\"line\":[{\"at\":" : ",{\"at\":") + text(point.at) + ",\"volume\":" + text(point.volume) + "}";
    if (!line.empty()) line += "]";
    if (const Tone& tone = levels.tone; tone != Tone{})
        line += ",\"tone\":{\"bass\":" + std::to_string(tone.bass) + ",\"clarity\":" + std::to_string(tone.clarity) + ",\"treble\":" + std::to_string(tone.treble) + "}";
    if (const Space& space = levels.space; space != Space{})
        line += ",\"space\":{\"room\":" + quoted(rooms.at(static_cast<std::size_t>(space.room))) + ",\"amount\":" + std::to_string(space.amount) + "}";
    return ",\"levels\":{\"volume\":" + text(levels.volume) + ",\"fadeIn\":" + std::to_string(levels.fadeIn) +
           ",\"fadeOut\":" + std::to_string(levels.fadeOut) + ",\"crossfade\":" + std::to_string(levels.crossfade) +
           ",\"balance\":" + text(levels.balance) + ",\"lowCut\":" + std::to_string(levels.lowCut) +
           ",\"even\":" + text(levels.even) + ",\"usual\":" + text(levels.usual) + ",\"under\":" + std::to_string(levels.under) +
           ",\"keepPitch\":" + (levels.keepPitch ? "true" : "false") + ",\"denoise\":" + std::to_string(levels.denoise) + line + "}";
}

std::string text(const Text& words) {
    if (words == Text{}) return {};
    return ",\"text\":{\"content\":" + quoted(words.content) + ",\"size\":" + text(words.size) +
           ",\"color\":" + std::to_string(words.color) + ",\"box\":" + (words.box ? "true" : "false") +
           ",\"font\":" + quoted(words.font) + ",\"bold\":" + (words.bold ? "true" : "false") + ",\"outline\":" + text(words.outline) +
           ",\"outlineColor\":" + std::to_string(words.outlineColor) + "}";
}

std::string text(const Cover& cover) {
    if (cover == Cover{}) return {};
    return ",\"cover\":{\"width\":" + text(cover.width) + ",\"height\":" + text(cover.height) + ",\"blur\":" + text(cover.blur) + "}";
}

std::string text(const std::vector<Pose>& path) {
    std::string out;
    for (const Pose& pose : path) {
        out += (out.empty() ? ",\"path\":[{\"at\":" : ",{\"at\":") + text(pose.at) + text(pose.placement);
        if (pose.width != Rational{0}) out += ",\"width\":" + text(pose.width) + ",\"height\":" + text(pose.height);
        out += "}";
    }
    return out.empty() ? out : out + "]";
}

constexpr std::array<std::string_view, 4> curveNames{"all", "red", "green", "blue"}; // in the order of Grade::curves

std::string text(const std::array<std::vector<CurvePoint>, 4>& curves) {
    std::string out;
    for (std::size_t i = 0; i < curves.size(); ++i) {
        if (curves[i].empty()) continue;
        out += (out.empty() ? "" : ",") + quoted(curveNames[i]) + ":[";
        for (const CurvePoint& point : curves[i]) out += (out.back() == '[' ? "[" : ",[") + text(point.from) + "," + text(point.to) + "]";
        out += "]";
    }
    return out.empty() ? out : ",\"curves\":{" + out + "}";
}

std::string text(const Grade& grade) {
    if (grade == Grade{}) return {};
    return ",\"grade\":{\"brightness\":" + text(grade.brightness) + ",\"contrast\":" + text(grade.contrast) +
           ",\"saturation\":" + text(grade.saturation) + ",\"warmth\":" + text(grade.warmth) +
           ",\"noGreen\":" + text(grade.noGreen) + ",\"noBlue\":" + text(grade.noBlue) +
           ",\"shadows\":" + text(grade.shadows) + ",\"highlights\":" + text(grade.highlights) + text(grade.curves) + "}";
}

constexpr std::array<std::string_view, 5> blends{"normal", "screen", "add", "multiply", "overlay"}; // in the order of Blend

// In the order of Crossing.
constexpr std::array<std::string_view, 9> crossings{"mix", "wipe-right", "wipe-left", "wipe-down", "wipe-up", "push-right", "push-left", "push-down", "push-up"};

std::string text(Crossing crossing) {
    if (crossing == Crossing::Mix) return {};
    return ",\"crossing\":" + quoted(crossings.at(static_cast<std::size_t>(crossing)));
}

std::string text(Blend blend) {
    if (blend == Blend::Normal) return {};
    return ",\"blend\":" + quoted(blends.at(static_cast<std::size_t>(blend)));
}

std::string text(const Look& look) {
    if (look == Look{}) return {};
    return ",\"look\":{\"file\":" + quoted(look.file) + ",\"strength\":" + text(look.strength) + "}";
}

std::string text(const Edge& edge) {
    if (edge == Edge{}) return {};
    return ",\"edge\":{\"round\":" + text(edge.round) + ",\"border\":" + text(edge.border) + ",\"color\":" + std::to_string(edge.color) + "}";
}

std::string text(const Clip& clip) {
    return "{\"id\":" + std::to_string(clip.id.value) + ",\"link\":" + std::to_string(clip.link.value) +
           ",\"asset\":" + std::to_string(clip.asset.value) + ",\"start\":" + std::to_string(clip.frames.start) +
           ",\"end\":" + std::to_string(clip.frames.end) + ",\"in\":" + text(clip.sourceIn) +
           ",\"speed\":" + text(clip.speed) + (clip.ramp == Rational{0} ? "" : ",\"ramp\":" + text(clip.ramp)) + ",\"reversed\":" + (clip.reversed ? "true" : "false") +
           text(clip.placement) + text(clip.levels) + text(clip.text) + text(clip.cover) + text(clip.path) + (clip.smooth ? ",\"smooth\":true" : "") + text(clip.grade) + text(clip.blend) + text(clip.crossing) + (clip.mirrored ? ",\"mirrored\":true" : "") + text(clip.edge) + text(clip.look) + "}";
}

std::string text(const std::optional<Clip>& clip) { return clip ? text(*clip) : "null"; }

Placement placement(const Json& json) {
    if (!json.has("placement")) return {};
    const Json& place = json["placement"];
    return {place["x"].rational(), place["y"].rational(), place["scale"].rational(), place["left"].rational(),
            place["top"].rational(), place["right"].rational(), place["bottom"].rational(), place["opacity"].rational(),
            place.has("turn") ? place["turn"].rational() : Rational{0}};
}

Levels levels(const Json& json) {
    if (!json.has("levels")) return {};
    const Json& found = json["levels"];
    std::vector<VolumePoint> line;
    if (found.has("line"))
        for (const Json& item : found["line"].as<Json::Array>()) line.push_back({item["at"].rational(), item["volume"].rational()});
    Tone tone;
    if (found.has("tone")) {
        const Json& parts = found["tone"];
        tone = {parts["bass"].as<std::int64_t>(), parts["clarity"].as<std::int64_t>(), parts["treble"].as<std::int64_t>()};
    }
    Space space;
    if (found.has("space")) {
        const auto room = std::find(rooms.begin(), rooms.end(), found["space"]["room"].as<std::string>());
        if (room == rooms.end()) throw Malformed();
        space = {static_cast<Room>(room - rooms.begin()), found["space"]["amount"].as<std::int64_t>()};
    }
    return {found["volume"].rational(), found["fadeIn"].as<std::int64_t>(), found["fadeOut"].as<std::int64_t>(),
            found.has("crossfade") ? found["crossfade"].as<std::int64_t>() : 0,
            found.has("balance") ? found["balance"].rational() : Rational{0},
            found.has("lowCut") ? found["lowCut"].as<std::int64_t>() : 0,
            found.has("even") ? found["even"].rational() : Rational{0}, found.has("even") ? found["usual"].rational() : Rational{0},
            found.has("under") ? found["under"].as<std::int64_t>() : 0,
            found.has("keepPitch") && found["keepPitch"].as<bool>(), std::move(line),
            found.has("denoise") ? found["denoise"].as<std::int64_t>() : 0, tone, space};
}

Text words(const Json& json) {
    if (!json.has("text")) return {};
    const Json& found = json["text"];
    const auto color = [&](std::string_view field) {
        const auto value = found[field].as<std::int64_t>();
        if (!std::in_range<std::uint32_t>(value)) throw Malformed();
        return static_cast<std::uint32_t>(value);
    };
    Text words{found["content"].as<std::string>(), found["size"].rational(), color("color"), found["box"].as<bool>()};
    if (!found.has("font")) return words;
    words.font = found["font"].as<std::string>();
    words.bold = found["bold"].as<bool>();
    words.outline = found["outline"].rational();
    words.outlineColor = color("outlineColor");
    return words;
}

Cover cover(const Json& json) {
    if (!json.has("cover")) return {};
    const Json& found = json["cover"];
    return {found["width"].rational(), found["height"].rational(), found["blur"].rational()};
}

std::vector<Pose> path(const Json& json) {
    std::vector<Pose> poses;
    if (json.has("path"))
        for (const Json& item : json["path"].as<Json::Array>()) {
            poses.push_back({item["at"].rational(), placement(item)});
            if (!item.has("width")) continue;
            poses.back().width = item["width"].rational();
            poses.back().height = item["height"].rational();
        }
    return poses;
}

std::array<std::vector<CurvePoint>, 4> curves(const Json& grade) {
    std::array<std::vector<CurvePoint>, 4> found;
    if (grade.has("curves"))
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (!grade["curves"].has(curveNames[i])) continue;
            for (const Json& point : grade["curves"][curveNames[i]].as<Json::Array>()) {
                const auto& pair = point.as<Json::Array>();
                if (pair.size() != 2) throw Malformed();
                found[i].push_back({pair[0].rational(), pair[1].rational()});
            }
        }
    return found;
}

Grade grade(const Json& json) {
    if (!json.has("grade")) return {};
    const Json& found = json["grade"];
    return {found["brightness"].rational(), found["contrast"].rational(), found["saturation"].rational(), found["warmth"].rational(),
            found.has("noGreen") ? found["noGreen"].rational() : Rational{0}, found.has("noBlue") ? found["noBlue"].rational() : Rational{0},
            found.has("shadows") ? found["shadows"].rational() : Rational{0}, found.has("highlights") ? found["highlights"].rational() : Rational{0},
            curves(found)};
}

Crossing crossing(const Json& json) {
    if (!json.has("crossing")) return Crossing::Mix;
    const auto found = std::find(crossings.begin(), crossings.end(), json["crossing"].as<std::string>());
    if (found == crossings.end()) throw Malformed();
    return static_cast<Crossing>(found - crossings.begin());
}

Blend blend(const Json& json) {
    if (!json.has("blend")) return Blend::Normal;
    const auto found = std::find(blends.begin(), blends.end(), json["blend"].as<std::string>());
    if (found == blends.end()) throw Malformed();
    return static_cast<Blend>(found - blends.begin());
}

Look look(const Json& json) {
    if (!json.has("look")) return {};
    return {json["look"]["file"].as<std::string>(), json["look"]["strength"].rational()};
}

Edge edge(const Json& json) {
    if (!json.has("edge")) return {};
    const Json& found = json["edge"];
    const auto color = found["color"].as<std::int64_t>();
    if (!std::in_range<std::uint32_t>(color)) throw Malformed();
    return {found["round"].rational(), found["border"].rational(), static_cast<std::uint32_t>(color)};
}

Clip clip(const Json& json) {
    return {{json["id"].id()},
            {json["link"].id()},
            {json["asset"].id()},
            {json["start"].as<std::int64_t>(), json["end"].as<std::int64_t>()},
            json["in"].rational(),
            json["speed"].rational(),
            json["reversed"].as<bool>(),
            placement(json),
            levels(json),
            words(json),
            cover(json),
            path(json),
            json.has("smooth") && json["smooth"].as<bool>(),
            grade(json),
            blend(json),
            look(json),
            json.has("ramp") ? json["ramp"].rational() : Rational{0},
            crossing(json), json.has("mirrored") && json["mirrored"].as<bool>(), edge(json)};
}

std::optional<Clip> optionalClip(const Json& json) {
    if (std::holds_alternative<std::nullptr_t>(json.value)) return std::nullopt;
    return clip(json);
}

std::string hex(std::uint64_t value) {
    std::string result(16, '0');
    for (std::size_t i = 16; i-- > 0; value >>= 4) result[i] = "0123456789abcdef"[value & 15];
    return result;
}

constexpr std::string_view seal = ",\n\"checksum\":\"";
constexpr std::string_view closing = "\"}\n";

} // namespace

std::uint64_t checksum(std::string_view data, std::uint64_t previous) {
    static const auto table = [] {
        std::array<std::uint64_t, 256> entries{};
        for (std::uint64_t i = 0; i < 256; ++i) {
            std::uint64_t entry = i;
            for (int bit = 0; bit < 8; ++bit) entry = entry & 1 ? (entry >> 1) ^ 0xc96c5795d7870f42 : entry >> 1;
            entries[i] = entry;
        }
        return entries;
    }();
    std::uint64_t state = ~previous;
    for (const char c : data) state = table[(state ^ static_cast<unsigned char>(c)) & 0xff] ^ (state >> 8);
    return ~state;
}

std::string manifest(const Session& session) {
    const auto sequence = session.snapshot();
    std::string out = "{\"schema\":" + std::to_string(schema) + ",\n\"revision\":" + std::to_string(session.revision()) +
                      ",\n\"nextId\":" + std::to_string(session.nextId()) + ",\n\"rate\":" + text(sequence->rate) +
                      ",\n\"sampleRate\":" + std::to_string(sequence->sampleRate) +
                      ",\n\"canvas\":[" + std::to_string(sequence->width) + "," + std::to_string(sequence->height) + "],\n\"assets\":[";
    const char* separator = "\n";
    for (const auto& [id, asset] : sequence->assets) {
        out += separator + ("{\"id\":" + std::to_string(id.value)) + ",\"start\":" + text(asset.start) +
               ",\"end\":" + text(asset.end) + ",\"file\":" + quoted(asset.file) +
               ",\"stream\":" + std::to_string(asset.stream) + "}";
        separator = ",\n";
    }
    out += "],\n\"tracks\":[";
    separator = "\n";
    for (const auto& track : sequence->tracks) {
        out += separator + ("{\"id\":" + std::to_string(track->id.value)) + ",\"kind\":\"" +
               (track->kind == TrackKind::Audio ? "audio" : "video") + "\",\"locked\":" +
               (track->state.locked ? "true" : "false") + ",\"muted\":" + (track->state.muted ? "true" : "false") +
               ",\"solo\":" + (track->state.solo ? "true" : "false") + ",\"clips\":[";
        separator = "\n";
        for (const auto& item : track->clips) {
            out += separator + text(item);
            separator = ",\n";
        }
        out += "]}";
        separator = ",\n";
    }
    out += "]";
    separator = ",\n\"markers\":[";
    for (const auto& [frame, name] : sequence->markers) {
        out += separator + ("[" + std::to_string(frame)) + "," + quoted(name) + "]";
        separator = ",";
    }
    if (!sequence->markers.empty()) out += "]";
    const std::string sum = hex(checksum(out));
    return out.append(seal).append(sum).append(closing);
}

Result<Session> readManifest(std::string_view data) {
    // Check the bytes first. Only an intact file is worth interpreting.
    const std::size_t tail = seal.size() + 16 + closing.size();
    if (data.size() < tail || !data.ends_with(closing)) return Error::Damaged;
    const auto body = data.substr(0, data.size() - tail);
    const auto end = data.substr(body.size());
    if (!end.starts_with(seal) || end.substr(seal.size(), 16) != hex(checksum(body))) return Error::Damaged;
    try {
        const Json json = Parser(data).document();
        const auto version = json["schema"].as<std::int64_t>();
        if (version > schema) return Error::NewerVersion;
        if (version < 1) return Error::Damaged;
        const auto hz = json["sampleRate"].as<std::int64_t>();
        if (!std::in_range<std::int32_t>(hz)) return Error::Damaged;
        Sequence sequence{.rate = json["rate"].rational(), .sampleRate = static_cast<std::int32_t>(hz), .assets = {}, .tracks = {}};
        if (version >= 3) {
            const auto& canvas = json["canvas"].as<Json::Array>();
            if (canvas.size() != 2) return Error::Damaged;
            const auto width = canvas[0].as<std::int64_t>(), height = canvas[1].as<std::int64_t>();
            if (!std::in_range<std::int32_t>(width) || !std::in_range<std::int32_t>(height)) return Error::Damaged;
            sequence.width = static_cast<std::int32_t>(width);
            sequence.height = static_cast<std::int32_t>(height);
        }
        for (const auto& item : json["assets"].as<Json::Array>()) {
            Asset asset{item["start"].rational(), item["end"].rational()};
            if (version >= 2) {
                asset.file = item["file"].as<std::string>();
                const auto stream = item["stream"].as<std::int64_t>();
                if (!std::in_range<int>(stream)) return Error::Damaged;
                asset.stream = static_cast<int>(stream);
            }
            if (!sequence.assets.emplace(AssetId{item["id"].id()}, std::move(asset)).second) return Error::Damaged;
        }
        for (const auto& item : json["tracks"].as<Json::Array>()) {
            const auto& kind = item["kind"].as<std::string>();
            if (kind != "video" && kind != "audio") return Error::Damaged;
            Track track{{item["id"].id()}, kind == "audio" ? TrackKind::Audio : TrackKind::Video,
                        {item["locked"].as<bool>(), version >= 6 && item["muted"].as<bool>(), version >= 6 && item["solo"].as<bool>()}, {}};
            for (const auto& entry : item["clips"].as<Json::Array>()) track.clips.push_back(clip(entry));
            sequence.tracks.push_back(std::make_shared<const Track>(std::move(track)));
        }
        if (json.has("markers"))
            for (const auto& item : json["markers"].as<Json::Array>()) {
                const auto& parts = item.as<Json::Array>();
                if (parts.size() != 2 || !sequence.markers.emplace(parts[0].as<std::int64_t>(), parts[1].as<std::string>()).second) return Error::Damaged;
            }
        return Session::restore(std::move(sequence), json["revision"].id(), json["nextId"].id());
    } catch (const Malformed&) {
        return Error::Damaged;
    }
}

bool isCurrent(std::string_view manifest) {
    return manifest.starts_with("{\"schema\":" + std::to_string(schema) + ",");
}

std::string record(const Record& record) {
    std::string out = "{\"revision\":" + std::to_string(record.revision) + ",\"nextId\":" +
                      std::to_string(record.nextId) + ",\"changes\":[";
    const char* separator = "";
    for (const auto& change : record.changes) {
        out += separator + ("[" + std::to_string(change.track.value)) + "," + text(change.before) + "," +
               text(change.after) + "]";
        separator = ",";
    }
    return out + "]}";
}

Result<Record> readRecord(std::string_view data) {
    try {
        const Json json = Parser(data).document();
        Record result{json["revision"].id(), json["nextId"].id(), {}};
        for (const auto& item : json["changes"].as<Json::Array>()) {
            const auto& parts = item.as<Json::Array>();
            if (parts.size() != 3) return Error::Damaged;
            result.changes.push_back({{parts[0].id()}, optionalClip(parts[1]), optionalClip(parts[2])});
        }
        return result;
    } catch (const Malformed&) {
        return Error::Damaged;
    }
}

} // namespace librestory::format
