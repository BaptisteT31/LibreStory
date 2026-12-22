// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string_view>
#include <utility>
#include <variant>

namespace librestory {

enum class Error {
    InvalidArgument,
    Overflow,
    StaleRevision,
    UnknownClip,
    UnknownTrack,
    UnknownAsset,
    LockedTrack,
    EmptyClip,
    BeforeStart,
    Overlap,
    OutsideSource,
    NoEditPoint,
    BrokenLink,
    NothingToUndo,
    NothingToRedo,
    AlreadyExists,
    NotFound,
    InUse,
    WriteFailed,
    Damaged,
    NewerVersion,
    ReadOnly,
    UnsupportedMedia,
    DecodeFailed,
    EncodeFailed,
    NoPicture,
    LimitReached,
    Cancelled,
    WorkerStopped, // keep last, the media protocol checks it
};

constexpr std::string_view name(Error error) {
    switch (error) {
    case Error::InvalidArgument: return "invalid-argument";
    case Error::Overflow: return "overflow";
    case Error::StaleRevision: return "stale-revision";
    case Error::UnknownClip: return "unknown-clip";
    case Error::UnknownTrack: return "unknown-track";
    case Error::UnknownAsset: return "unknown-asset";
    case Error::LockedTrack: return "locked-track";
    case Error::EmptyClip: return "empty-clip";
    case Error::BeforeStart: return "before-start";
    case Error::Overlap: return "overlap";
    case Error::OutsideSource: return "outside-source";
    case Error::NoEditPoint: return "no-edit-point";
    case Error::BrokenLink: return "broken-link";
    case Error::NothingToUndo: return "nothing-to-undo";
    case Error::NothingToRedo: return "nothing-to-redo";
    case Error::AlreadyExists: return "already-exists";
    case Error::NotFound: return "not-found";
    case Error::InUse: return "in-use";
    case Error::WriteFailed: return "write-failed";
    case Error::Damaged: return "damaged";
    case Error::NewerVersion: return "newer-version";
    case Error::ReadOnly: return "read-only";
    case Error::UnsupportedMedia: return "unsupported-media";
    case Error::DecodeFailed: return "decode-failed";
    case Error::EncodeFailed: return "encode-failed";
    case Error::NoPicture: return "no-picture";
    case Error::LimitReached: return "limit-reached";
    case Error::Cancelled: return "cancelled";
    case Error::WorkerStopped: return "worker-stopped";
    }
    return "unknown";
}

// A value or a typed error. Reading the wrong side throws std::bad_variant_access.
template <class T>
class [[nodiscard]] Result {
public:
    Result(T value) : state_(std::move(value)) {}
    Result(Error error) : state_(error) {}
    explicit operator bool() const { return state_.index() == 0; }
    const T& value() const& { return std::get<0>(state_); }
    T&& value() && { return std::get<0>(std::move(state_)); }
    const T& operator*() const { return value(); }
    const T* operator->() const { return &value(); }
    Error error() const { return std::get<1>(state_); }

private:
    std::variant<T, Error> state_;
};

} // namespace librestory
