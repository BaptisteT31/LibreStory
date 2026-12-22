// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <filesystem>
#include <string>

#include "core/runtime/service.hpp"

namespace librestory {

struct ServiceLimits {
    std::size_t memory = std::size_t{4} << 30; // of the process, which ends when it needs more
};

// Starts a program that inherits three pipes and nothing else. It ends with this
// process, also after a crash, and cannot start other programs.
// ponytail: it runs with the rights of the user and can read their files. An
// AppContainer needs the files to be opened on this side first.
std::unique_ptr<Service> startService(const std::filesystem::path& program, const ServiceLimits& = {});

// The other side, inside the program that was started.
class ServiceEnd {
public:
    // Null if the program was started by hand.
    static std::unique_ptr<ServiceEnd> connect(const std::wstring& commandLine);
    ~ServiceEnd();
    // Both wait. False when the owner is gone.
    bool receive(void* data, std::size_t size);
    bool send(const void* data, std::size_t size);
    // Number of the next request to give up. Zero when the owner is gone.
    std::uint64_t cancelled();

private:
    ServiceEnd(void* in, void* out, void* cancels) : in_(in), out_(out), cancels_(cancels) {}
    void *in_, *out_, *cancels_;
};

std::filesystem::path programFolder();
std::wstring commandLine();

} // namespace librestory
