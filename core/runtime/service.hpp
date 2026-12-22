// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace librestory {

// Another process that answers one message at a time. The destructor ends it.
class Service {
public:
    enum class Read { Done, Waiting, Gone };

    virtual ~Service() = default;
    // Small messages only. False if the process is gone.
    virtual bool send(const void* data, std::size_t size) = 0;
    // Asks the process to give up one request. The answer still comes.
    virtual void cancel(std::uint64_t request) = 0;
    // Memory that the process also sees, for large answers. The first bytes are
    // readable after this call. Null if there is not enough memory. The process
    // can change them at any time, so copy them once and check the copy.
    virtual const void* shared(std::size_t size) = 0;
    // Continues to fill the same buffer until it is complete. Waiting means that
    // the time passed first: call again with the same arguments.
    virtual Read receive(void* data, std::size_t size, std::chrono::milliseconds) = 0;
};

// Size of the shared memory. It costs nothing until it is used.
inline constexpr std::size_t sharedBytes = std::size_t{1} << 28;

// Null if the process cannot start.
using Services = std::function<std::unique_ptr<Service>()>;

} // namespace librestory
