// SPDX-License-Identifier: GPL-3.0-only
#include "workers/media/exchange.hpp"

#include <algorithm>

#include "core/result.hpp"

namespace librestory::protocol {

std::optional<Answer> exchange(std::unique_ptr<Service>& service, const Header& header, const std::string& body, std::chrono::milliseconds limit,
                               std::chrono::milliseconds grace, std::stop_token stop, bool& cancelled) {
    using Clock = std::chrono::steady_clock;
    cancelled = false;
    Header reply{};
    Answer answer;
    // The process may still write into these, so it ends before they do.
    const auto lost = [&]() -> std::optional<Answer> {
        service.reset();
        return std::nullopt;
    };
    std::string message(reinterpret_cast<const char*>(&header), sizeof header);
    message += body;
    if (!service->send(message.data(), message.size())) return lost();

    // The process watches its own limits. This one is for a process that hangs.
    auto deadline = Clock::now() + limit + grace;
    const auto receive = [&](void* data, std::size_t size) {
        while (true) {
            const auto read = service->receive(data, size, std::chrono::milliseconds{10});
            if (read != Service::Read::Waiting) return read == Service::Read::Done;
            if (stop.stop_requested() && !cancelled) {
                cancelled = true;
                service->cancel(header.number);
                deadline = std::min(deadline, Clock::now() + grace);
            }
            if (Clock::now() > deadline) return false;
        }
    };
    if (!receive(&reply, sizeof reply)) return lost();
    if (reply.number != header.number || reply.size > largestAnswer || reply.kind > 1 + static_cast<std::uint32_t>(Error::WorkerStopped)) {
        cancelled = false; // nonsense is always the fault of the process
        return lost();
    }
    answer.status = reply.kind;
    answer.body.resize(reply.size);
    if (reply.size && !receive(answer.body.data(), answer.body.size())) return lost();
    return answer;
}

} // namespace librestory::protocol
