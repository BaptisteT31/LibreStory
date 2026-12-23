// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <filesystem>
#include <string>

#include "core/runtime/byte_source.hpp"
#include "core/runtime/service.hpp"

namespace librestory {

struct ServiceLimits {
    std::size_t memory = std::size_t{4} << 30; // of the process, which ends when it needs more
};

// Starts a program that inherits three pipes, one block of memory and nothing else. It ends with this
// process, also after a crash, and cannot start other programs. It runs in an
// AppContainer without any capability: Windows refuses it the files of the user,
// the network and other processes. It only reads files that this side lends.
// The program must not need DLLs from a folder that AppContainers cannot read.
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
    // The memory that the owner reads, sharedBytes long. Only the part that the
    // owner made ready can be used.
    void* shared() const { return shared_; }
    // The file that the owner lent under this number. Call it once for each.
    static std::shared_ptr<ByteSource> borrowed(std::uint64_t);
    // Number of the next request to give up. Zero when the owner is gone.
    std::uint64_t cancelled();

private:
    ServiceEnd(void* in, void* out, void* cancels, void* shared) : in_(in), out_(out), cancels_(cancels), shared_(shared) {}
    void *in_, *out_, *cancels_, *shared_;
};

std::filesystem::path programFolder();
std::wstring commandLine();

} // namespace librestory
