// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace librestory {

// Durable file operations the project store needs. A call that returns true has
// reached the device as far as the system reports. A failed call may leave
// partial data, which the store must tolerate. Tests replace this interface to
// stop at every step.
class Files {
public:
    virtual ~Files() = default;
    virtual bool exists(const std::filesystem::path&) = 0;
    // Nothing if the file is missing, unreadable or larger than the limit.
    virtual std::optional<std::string> read(const std::filesystem::path&, std::uint64_t limit) = 0;
    virtual bool write(const std::filesystem::path&, std::string_view) = 0;
    // Drops everything after the offset, then writes. Creates a missing file.
    virtual bool writeAt(const std::filesystem::path&, std::uint64_t offset, std::string_view) = 0;
    // Atomic within one folder. Replaces the destination.
    virtual bool replace(const std::filesystem::path& from, const std::filesystem::path& to) = 0;
    virtual bool remove(const std::filesystem::path&) = 0;
    virtual std::vector<std::filesystem::path> list(const std::filesystem::path& folder) = 0;
    // Exclusive until the handle is released, also after a crash. Null if taken.
    virtual std::shared_ptr<void> lock(const std::filesystem::path&) = 0;
};

} // namespace librestory
