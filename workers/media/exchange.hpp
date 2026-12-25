// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <memory>
#include <stop_token>

#include "core/runtime/service.hpp"
#include "workers/media/protocol.hpp"

namespace librestory::protocol {

struct Answer {
    std::uint32_t status = 0; // 0, or 1 + Error
    std::string body = {};
};

// Sends one request and waits for its answer. Ends the process and returns nothing if
// it is gone, sends nonsense or takes longer than the limit and the grace. Once
// stopped, the process is told, and has the grace to answer.
std::optional<Answer> exchange(std::unique_ptr<Service>&, const Header&, const std::string& body, std::chrono::milliseconds limit,
                               std::chrono::milliseconds grace, std::stop_token, bool& cancelled);

} // namespace librestory::protocol
