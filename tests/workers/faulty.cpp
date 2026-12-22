// SPDX-License-Identifier: GPL-3.0-only
// The media process with faults on request. The name of a file chooses the fault.
#include <chrono>
#include <fstream>
#include <thread>
#include <vector>

#include "workers/media/protocol.hpp"
#include "workers/media/serve.hpp"

int main() {
    using namespace librestory;
    const auto end = ServiceEnd::connect(commandLine());
    if (!end) return 1;
    return serveMedia(*end, [](ServiceEnd& out, const std::string& path) {
        const auto named = [&](const char* fault) { return path.find(fault) != std::string::npos; };
        const auto crash = [] { *static_cast<volatile int*>(nullptr) = 1; };
        if (named("crash")) crash();
        if (named("once")) {
            const std::filesystem::path mark(path + ".mark");
            if (!std::filesystem::exists(mark)) {
                std::ofstream(mark) << 1;
                crash();
            }
        }
        if (named("slow")) std::this_thread::sleep_for(std::chrono::milliseconds{500});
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
