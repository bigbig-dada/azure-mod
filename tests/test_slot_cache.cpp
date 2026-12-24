#include "apmod/slot_cache.hpp"

#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {

#define CHECK(condition) do { \
    if (!(condition)) throw std::runtime_error(#condition); \
} while (false)

using Cache = apmod::AsyncLruCache<int>;
using Entry = apmod::SlotCacheEntry<int>;

Cache::Loader immediate_loader(std::uint64_t bytes = 10) {
    return [bytes](std::size_t slot) -> apmod::Result<Entry> {
        return {true, Entry{std::make_shared<int>(static_cast<int>(slot)), bytes}, {}};
    };
}

void wait_ready(Cache& cache, std::size_t slot) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!cache.ready(slot)) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        cache.poll();
        if (!cache.ready(slot)) std::this_thread::yield();
    }
}

void test_async_fallback() {
    Cache cache(4, 20);
    std::promise<void> release;
    auto gate = release.get_future().share();
    cache.set_loader([gate](std::size_t slot) -> apmod::Result<Entry> {
        if (slot == 1) gate.wait();
        return {true, Entry{std::make_shared<int>(static_cast<int>(slot)), 10}, {}};
    });
    cache.request(0);
    wait_ready(cache, 0);
    cache.set_active(1);
    try {
        cache.request(1);
        CHECK(cache.busy());
        CHECK(!cache.poll());
        const auto fallback = cache.get(1);
        CHECK(fallback && *fallback == 0 && cache.fallbacks() == 1);
    } catch (...) {
        release.set_value();
        throw;
    }
    release.set_value();
    wait_ready(cache, 1);
    const auto selected = cache.get(1);
    CHECK(selected && *selected == 1 && cache.bytes() == 20 && cache.resident_count() == 2);
}

void test_lru_and_budget() {
    Cache cache(4, 20);
    cache.set_loader(immediate_loader());
    cache.request(0);
    wait_ready(cache, 0);
    cache.request(1);
    wait_ready(cache, 1);
    cache.set_active(0);
    cache.request(2);
    wait_ready(cache, 2);
    CHECK(cache.ready(0) && !cache.ready(1) && cache.ready(2));
    CHECK(cache.evictions() == 1 && cache.bytes() == 20);
    const auto fallback = cache.get(1);
    CHECK(fallback && *fallback == 0 && cache.fallbacks() == 1);

    Cache queued(4, 20);
    queued.set_loader(immediate_loader());
    queued.request_all();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (queued.busy()) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        queued.poll();
        std::this_thread::yield();
    }
    for (std::size_t slot = 0; slot < 4; ++slot) queued.poll();
    CHECK(queued.resident_count() == 2 && queued.bytes() == 20 && queued.evictions() == 2);

    Cache rejected(2, 20);
    rejected.set_loader(immediate_loader(30));
    rejected.request(0);
    while (rejected.busy()) {
        rejected.poll();
        std::this_thread::yield();
    }
    rejected.poll();
    CHECK(!rejected.ready(0) && !rejected.error(0).empty() && rejected.bytes() == 0);

    Cache pinned_default(2, 15);
    pinned_default.set_loader(immediate_loader());
    pinned_default.request(0);
    wait_ready(pinned_default, 0);
    pinned_default.set_active(1);
    pinned_default.request(1);
    while (pinned_default.busy()) {
        pinned_default.poll();
        std::this_thread::yield();
    }
    pinned_default.poll();
    CHECK(pinned_default.ready(0) && !pinned_default.ready(1));
    CHECK(!pinned_default.error(1).empty() && pinned_default.evictions() == 0);

    Cache failed(1, 20);
    failed.set_loader([](std::size_t) -> apmod::Result<Entry> {
        return {false, {}, "synthetic load failure"};
    });
    failed.request(0);
    while (failed.busy()) failed.poll();
    failed.poll();
    CHECK(!failed.ready(0) && failed.error(0) == "synthetic load failure");

    Cache thrown(1, 20);
    thrown.set_loader([](std::size_t) -> apmod::Result<Entry> {
        throw std::runtime_error("synthetic exception");
    });
    thrown.request(0);
    while (thrown.busy()) {
        thrown.poll();
        std::this_thread::yield();
    }
    thrown.poll();
    CHECK(!thrown.ready(0) && thrown.error(0) == "synthetic exception");
}

} // namespace

int main() try {
    test_async_fallback();
    test_lru_and_budget();
    std::cout << "Async LRU slot cache tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
