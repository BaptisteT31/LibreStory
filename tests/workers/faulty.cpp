// SPDX-License-Identifier: GPL-3.0-only
// The media process with faults on request. The name of a file chooses the fault.
#include <winsock2.h>
#include <windows.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "workers/media/protocol.hpp"
#include "workers/media/serve.hpp"

namespace {

std::filesystem::path decoded(const std::string& path) { return std::u8string(path.begin(), path.end()); }

// True for a process in a container that has no right at all, so none to use a network.
bool confined() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD inside = 0, size = 0;
    alignas(TOKEN_GROUPS) std::array<std::byte, 4096> rights{};
    const bool known = GetTokenInformation(token, TokenIsAppContainer, &inside, sizeof inside, &size) &&
                       GetTokenInformation(token, TokenCapabilities, rights.data(), static_cast<DWORD>(rights.size()), &size);
    CloseHandle(token);
    return known && inside && reinterpret_cast<const TOKEN_GROUPS*>(rights.data())->GroupCount == 0;
}

// True if Windows lets this process do anything that it must not.
bool escapes(const std::string& path) {
    const auto file = decoded(path);
    const auto opens = [&](const std::filesystem::path& name, DWORD access, DWORD how) {
        const HANDLE made = CreateFileW(name.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, how, 0, nullptr);
        if (made != INVALID_HANDLE_VALUE) CloseHandle(made);
        return made != INVALID_HANDLE_VALUE || GetLastError() != ERROR_ACCESS_DENIED;
    };
    if (opens(file, GENERIC_READ, OPEN_EXISTING) || opens(file, GENERIC_WRITE, OPEN_EXISTING)) return true;
    if (opens(file.parent_path() / "made.txt", GENERIC_WRITE, CREATE_ALWAYS)) return true;
    if (const HANDLE parent = OpenProcess(PROCESS_VM_READ, FALSE, static_cast<DWORD>(std::strtoul(std::getenv("LIBRESTORY_TEST_OWNER"), nullptr, 10)))) {
        CloseHandle(parent);
        return true;
    }
    // An address for documentation, which nobody answers. Without a sandbox this
    // times out, and Windows does not refuse it.
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return false;
    const SOCKET out = socket(AF_INET, SOCK_STREAM, 0);
    u_long later = 1;
    ioctlsocket(out, FIONBIO, &later);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(80);
    to.sin_addr.s_addr = htonl(0xC0000201);
    connect(out, reinterpret_cast<const sockaddr*>(&to), sizeof to);
    fd_set failed{1, {out}};
    const timeval wait{2, 0};
    int error = 0, size = sizeof error;
    select(0, nullptr, nullptr, &failed, &wait);
    getsockopt(out, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
    // Without a connection there is no way to that address, and Windows says so before it
    // looks at the sandbox. Then what this process may do has to answer.
    if (error == WSAENETUNREACH || error == WSAEHOSTUNREACH) return !confined();
    return error != WSAEACCES;
}

} // namespace

int main() {
    using namespace librestory;
    const auto end = ServiceEnd::connect(commandLine());
    if (!end) return 1;
    return serveMedia(*end, [](ServiceEnd& out, const std::string& path) {
        const auto named = [&](const char* fault) { return path.find(fault) != std::string::npos; };
        const auto crash = [] { *static_cast<volatile int*>(nullptr) = 1; };
        if (named("crash")) crash();
        if (named("once")) {
            // The test lets this program write here, and into no other file.
            const std::filesystem::path mark = decoded(path + ".mark");
            if (std::ifstream(mark).peek() == std::ifstream::traits_type::eof() && std::ofstream(mark) << 1 << std::flush) crash();
        }
        if (named("escape") && escapes(path)) crash();
        if (named("slow")) std::this_thread::sleep_for(std::chrono::milliseconds{named("slower") ? 2000 : 500});
        if (named("hang")) std::this_thread::sleep_for(std::chrono::hours{1});
        if (named("memory")) {
            std::vector<std::vector<char>> all;
            while (true) all.emplace_back(std::size_t{64} << 20, 'x');
        }
        if (named("garbage")) {
            const protocol::Header lie{12345, 0, 0xffffffff};
            out.send(&lie, sizeof lie);
        }
        if (named("partial")) {
            const protocol::Header half{1, 0, 1000};
            out.send(&half, sizeof half);
            std::_Exit(0);
        }
    });
}
