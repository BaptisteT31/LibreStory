// SPDX-License-Identifier: GPL-3.0-only
#include "engine/video/rows.hpp"

#include <condition_variable>
#include <list>
#include <mutex>
#include <system_error>
#include <thread>

namespace librestory {
namespace {

int most() { return static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u)); }

// Never destroyed, see runTogether().
class Pool {
public:
    Pool() {
        try {
            for (int i = 1; i < most(); ++i) std::thread([this] { help(); }).detach();
        } catch (const std::system_error&) {
            // Fewer threads do the same work.
        }
    }

    void run(int workers, const std::function<void(int)>& work) {
        std::unique_lock lock(mutex_);
        const auto batch = batches_.insert(batches_.end(), Batch{&work, workers});
        lock.unlock();
        for (int i = 1; i < workers; ++i) wanted_.notify_one();
        // The others use the caller's variables, so they have to end before it does.
        struct End {
            Pool& pool;
            std::list<Batch>::iterator batch;
            ~End() {
                std::unique_lock still(pool.mutex_);
                batch->next = batch->workers; // nobody joins any more
                pool.left_.wait(still, [&] { return batch->busy == 0; });
                pool.batches_.erase(batch);
            }
        } end{*this, batch};
        work(0);
    }

private:
    struct Batch {
        const std::function<void(int)>* work;
        int workers, next = 1, busy = 0;
    };

    void help() {
        std::unique_lock lock(mutex_);
        for (;;) {
            auto batch = batches_.end();
            const auto open = [&] {
                batch = std::find_if(batches_.begin(), batches_.end(), [](const Batch& b) { return b.next < b.workers; });
                return batch != batches_.end();
            };
            wanted_.wait(lock, open);
            const int worker = batch->next++;
            ++batch->busy;
            lock.unlock();
            (*batch->work)(worker);
            lock.lock();
            if (--batch->busy == 0) left_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable wanted_, left_;
    std::list<Batch> batches_; // of all callers, oldest first
};

} // namespace

void runTogether(int workers, const std::function<void(int)>& run) {
    if (workers <= 1) return run(0);
    // The threads end with the process. Stopping them while it exits can wait forever:
    // the C runtime holds a lock then, which the standard library needs to stop a thread.
    static Pool& pool = *new Pool;
    pool.run(workers, run);
}

int workersFor(std::size_t pixels) { return static_cast<int>(std::min<std::size_t>(pixels / 200'000 + 1, static_cast<std::size_t>(most()))); }

} // namespace librestory
