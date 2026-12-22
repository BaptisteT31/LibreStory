// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <mutex>
#include <stop_token>
#include <utility>

namespace librestory {

// Only the newest request may publish. Starting a request cancels the previous
// one, so a slow worker can never replace a newer picture.
class Requests {
public:
    class Ticket {
    public:
        bool cancelled() const { return stop_.stop_requested(); }
        std::stop_token token() const { return stop_; }

    private:
        friend class Requests;
        Ticket(std::uint64_t generation, std::stop_token stop) : generation_(generation), stop_(std::move(stop)) {}
        std::uint64_t generation_;
        std::stop_token stop_;
    };

    Ticket begin() {
        std::stop_source previous;
        std::lock_guard lock(mutex_);
        previous = std::exchange(current_, std::stop_source{});
        previous.request_stop(); // stop callbacks run here and must not call back
        return {++generation_, current_.get_token()};
    }

    void cancel() { (void)begin(); }

    // Runs publish and returns true only if the ticket is still the newest.
    template <class Publish>
    bool finish(const Ticket& ticket, Publish&& publish) {
        std::lock_guard lock(mutex_);
        if (ticket.generation_ != generation_) return false;
        std::forward<Publish>(publish)();
        return true;
    }

private:
    std::mutex mutex_;
    std::stop_source current_;
    std::uint64_t generation_ = 0;
};

} // namespace librestory
