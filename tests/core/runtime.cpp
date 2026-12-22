// SPDX-License-Identifier: GPL-3.0-only
#include <atomic>
#include <thread>
#include <vector>

#include "core/runtime/lease_cache.hpp"
#include "core/runtime/requests.hpp"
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

} // namespace

int main() {
    leasesStayInsideTheBound();
    onlyTheNewestRequestPublishes();
    slowWorkersNeverReplaceANewerResult();
}
