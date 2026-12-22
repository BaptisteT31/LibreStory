// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>

#include "core/time/time.hpp"

// Messages between the editor and its media process. Both come from one build,
// so there is no version. The editor still checks every answer, because damaged
// media can take over the process that sends it.
namespace librestory::protocol {

enum class Request : std::uint32_t { Inspect, OpenVideo, FindPicture, ReadImage, OpenAudio, ReadSamples, Close };

struct Header {
    std::uint64_t number; // of the request, from 1
    std::uint32_t kind;   // Request, or 0 for a value and 1 + Error in an answer
    std::uint32_t size;   // of the body
};

inline constexpr std::uint32_t largestRequest = 1u << 17;
inline constexpr std::uint32_t largestAnswer = 1u << 28;

struct Malformed : std::runtime_error {
    Malformed() : std::runtime_error("message") {}
};

class Writer {
public:
    template <class T>
        requires std::is_arithmetic_v<T>
    Writer& put(T value) {
        body.append(reinterpret_cast<const char*>(&value), sizeof value);
        return *this;
    }
    Writer& put(const Rational& value) { return put(value.num()).put(value.den()); }
    Writer& put(const std::string& value) {
        put(static_cast<std::uint32_t>(value.size()));
        body += value;
        return *this;
    }
    std::string body;
};

class Reader {
public:
    explicit Reader(const std::string& body) : at_(body.data()), left_(body.size()) {}

    template <class T>
        requires std::is_arithmetic_v<T>
    T get() {
        T value;
        copy(&value, sizeof value);
        return value;
    }
    bool flag() { return get<std::uint8_t>() != 0; } // any other byte in a bool is undefined
    Rational rational() {
        const auto num = get<std::int64_t>(), den = get<std::int64_t>();
        if (den <= 0) throw Malformed();
        return {num, den};
    }
    std::string string() {
        std::string value(checked(get<std::uint32_t>()), '\0');
        copy(value.data(), value.size());
        return value;
    }
    void copy(void* target, std::size_t size) {
        checked(size);
        if (size) std::memcpy(target, at_, size);
        at_ += size;
        left_ -= size;
    }
    void finish() const {
        if (left_) throw Malformed();
    }

private:
    std::size_t checked(std::size_t size) const {
        if (size > left_) throw Malformed();
        return size;
    }
    const char* at_;
    std::size_t left_;
};

} // namespace librestory::protocol
