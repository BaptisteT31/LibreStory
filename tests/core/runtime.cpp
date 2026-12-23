// SPDX-License-Identifier: GPL-3.0-only
#include <cstdint>
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

#include "core/runtime/lease_cache.hpp"
#include "core/runtime/requests.hpp"
#include "core/runtime/recycled.hpp"
#include "tests/check.hpp"

using namespace librestory;

namespace {

void leasesStayInsideTheBound() {
    LeaseCache<int, int> cache(100);
    auto one = cache.insert(1, 11, 40);
    cache.insert(2, 22, 40);
    CHECK(cache.find(1) && cache.bytes() == 80);
    cache.insert(3, 33, 40); // evicts 2: 1 is leased and more recent
    CHECK(!cache.find(2) && cache.find(1) && cache.find(3) && cache.bytes() == 80);
    const auto three = cache.find(3);
    CHECK(!cache.insert(4, 44, 40) && cache.bytes() == 80); // everything is leased
    CHECK(!cache.insert(5, 55, 101));
    CHECK(*cache.insert(1, 99, 40) == 11); // an existing value is never replaced
    one.reset();
    CHECK(cache.insert(4, 44, 40) && !cache.find(1) && *three == 33);
}

void onlyTheNewestRequestPublishes() {
    Requests requests;
    const auto old = requests.begin();
    const auto current = requests.begin();
    CHECK(old.cancelled() && !current.cancelled());
    CHECK(!requests.finish(old, [] { CHECK(false); }));
    int published = 0;
    CHECK(requests.finish(current, [&] { ++published; }) && published == 1);
    requests.cancel();
    CHECK(current.cancelled() && !requests.finish(current, [] { CHECK(false); }));
}

void slowWorkersNeverReplaceANewerResult() {
    Requests requests;
    std::atomic<int> newest = 0;
    int shown = 0; // written under the lock of Requests
    std::vector<std::jthread> workers;
    for (int i = 1; i <= 200; ++i) {
        const auto ticket = requests.begin();
        newest = i;
        workers.emplace_back([&, ticket, i] {
            if (i % 3 == 0) std::this_thread::yield();
            requests.finish(ticket, [&] {
                CHECK(i > shown);
                shown = i;
            });
        });
    }
    workers.clear();
    CHECK(shown == newest);
}

// Blocks of one size come back, and never belong to two owners at a time.
void recyclesMemory() {
    using Values = std::vector<std::uint32_t, Recycled<std::uint32_t>>;
    constexpr std::size_t count = 600'000; // more than a megabyte
    const auto place = [](std::size_t n) { return reinterpret_cast<std::uintptr_t>(Values(n, 7).data()); };
    Values other(count + 1, 3);
    const auto first = place(count);
    CHECK(place(count) == first);
    {
        const Values a(count, 1), b(count, 2);
        CHECK(reinterpret_cast<std::uintptr_t>(a.data()) == first && a.data() != b.data() && a[count - 1] == 1 && b[0] == 2);
    }
    // A block that is too small is never handed out.
    for (std::size_t i = 0; i < 20; ++i) {
        Values one(count + i * 1000, static_cast<std::uint32_t>(i));
        CHECK(one.size() == count + i * 1000 && one.back() == i);
    }
    CHECK(other.back() == 3);
    std::atomic<int> wrong = 0;
    {
        std::vector<std::jthread> threads;
        for (std::uint32_t t = 0; t < 6; ++t)
            threads.emplace_back([&wrong, t] {
                for (std::uint32_t i = 0; i < 200'000; ++i) {
                    constexpr std::size_t bytes = Recycler::smallest;
                    auto* const mine = static_cast<std::uint32_t*>(Recycler::take(bytes));
                    const std::atomic_ref<std::uint32_t> mark(*mine);
                    mark = t * 1'000'000 + i;
                    if (i % 16 == 0) std::this_thread::yield();
                    wrong += mark != t * 1'000'000 + i;
                    Recycler::give(mine, bytes);
                }
            });
    }
    CHECK(wrong == 0);
}

} // namespace

int main() {
    recyclesMemory();
    leasesStayInsideTheBound();
    onlyTheNewestRequestPublishes();
    slowWorkersNeverReplaceANewerResult();
}
