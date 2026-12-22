// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/project/files.hpp"

namespace librestory {

class WindowsFiles : public Files {
public:
    bool exists(const std::filesystem::path&) override;
    std::optional<std::string> read(const std::filesystem::path&, std::uint64_t limit) override;
    bool write(const std::filesystem::path&, std::string_view) override;
    bool writeAt(const std::filesystem::path&, std::uint64_t offset, std::string_view) override;
    bool replace(const std::filesystem::path& from, const std::filesystem::path& to) override;
    bool remove(const std::filesystem::path&) override;
    std::vector<std::filesystem::path> list(const std::filesystem::path& folder) override;
    std::shared_ptr<void> lock(const std::filesystem::path&) override;
};

} // namespace librestory
