// SPDX-License-Identifier: GPL-3.0-only
#include "platform/windows/files.hpp"

#include <windows.h>

#include <algorithm>

namespace librestory {
namespace {

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

Handle open(const std::filesystem::path& path, DWORD access, DWORD share, DWORD creation, DWORD flags) {
    const HANDLE handle = CreateFileW(path.c_str(), access, share, nullptr, creation, flags, nullptr);
    return {handle == INVALID_HANDLE_VALUE ? nullptr : handle, &CloseHandle};
}

// Other programs, such as virus scanners, can hold a new file for a moment. Tries
// again for about a second. A folder without permission gives the same error.
template <class Work>
auto patiently(const Work& work) {
    for (DWORD pause = 5;; pause *= 2) {
        auto result = work();
        const DWORD error = result ? ERROR_SUCCESS : GetLastError();
        if (pause > 640 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED && error != ERROR_LOCK_VIOLATION)) return result;
        Sleep(pause);
    }
}

bool writeAll(HANDLE file, std::string_view data) {
    while (!data.empty()) {
        const DWORD size = static_cast<DWORD>(std::min<std::size_t>(data.size(), 1u << 24));
        DWORD written = 0;
        if (!WriteFile(file, data.data(), size, &written, nullptr) || !written) return false;
        data.remove_prefix(written);
    }
    return FlushFileBuffers(file) != 0;
}

} // namespace

bool WindowsFiles::exists(const std::filesystem::path& path) {
    // A path that cannot be inspected counts as present, so it is never overwritten.
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    const DWORD error = GetLastError();
    return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
}

std::optional<std::string> WindowsFiles::read(const std::filesystem::path& path, std::uint64_t limit) {
    const auto file = open(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL);
    LARGE_INTEGER size{};
    if (!file || !GetFileSizeEx(file.get(), &size) || static_cast<std::uint64_t>(size.QuadPart) > limit)
        return std::nullopt;
    std::string data(static_cast<std::size_t>(size.QuadPart), '\0');
    for (std::size_t done = 0; done < data.size();) {
        const DWORD wanted = static_cast<DWORD>(std::min<std::size_t>(data.size() - done, 1u << 24));
        DWORD count = 0;
        if (!ReadFile(file.get(), data.data() + done, wanted, &count, nullptr) || !count) return std::nullopt;
        done += count;
    }
    return data;
}

bool WindowsFiles::write(const std::filesystem::path& path, std::string_view data) {
    const auto file = patiently([&] { return open(path, GENERIC_WRITE, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL); });
    return file && writeAll(file.get(), data);
}

bool WindowsFiles::writeAt(const std::filesystem::path& path, std::uint64_t offset, std::string_view data) {
    const auto file = patiently([&] { return open(path, GENERIC_WRITE, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL); });
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    return file && SetFilePointerEx(file.get(), position, nullptr, FILE_BEGIN) && SetEndOfFile(file.get()) &&
           writeAll(file.get(), data);
}

bool WindowsFiles::replace(const std::filesystem::path& from, const std::filesystem::path& to) {
    return patiently([&] { return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0; });
}

bool WindowsFiles::remove(const std::filesystem::path& path) { return DeleteFileW(path.c_str()) != 0; }

std::vector<std::filesystem::path> WindowsFiles::list(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> paths;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
        paths.push_back(entry->path());
    return paths;
}

std::shared_ptr<void> WindowsFiles::lock(const std::filesystem::path& path) {
    return open(path, GENERIC_WRITE, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE);
}

} // namespace librestory
