// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <functional>

namespace librestory {

// Calls run(0) on this thread and run(1) to run(workers - 1) on others that are free.
// Those that come too late are not used, so run() has to share out the work itself. The
// threads stay for the next call. Starting some for each picture made an export with
// colors about a fifth slower.
void runTogether(int workers, const std::function<void(int worker)>& run);

// Calls work(row, worker) for every row, on several threads if that is worth it.
template <class Work>
void forRows(int rows, int workers, const Work& work) {
    constexpr int together = 16;
    std::atomic<int> next = 0;
    runTogether(workers, [&](int worker) {
        for (int from; (from = next.fetch_add(together)) < rows;)
            for (int y = from; y < std::min(from + together, rows); ++y) work(y, worker);
    });
}

int workersFor(std::size_t pixels);

} // namespace librestory
