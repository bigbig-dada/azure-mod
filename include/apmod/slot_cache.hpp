#pragma once

#include "apmod/types.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <stdexcept>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace apmod {

template <typename T>
struct SlotCacheEntry {
    std::shared_ptr<const T> value;
    std::uint64_t bytes = 0;
};

// Controller-thread API: request/get/poll are non-blocking. One loader runs in
// the background; completed entries are admitted only if the LRU set fits.
template <typename T>
class AsyncLruCache {
public:
    using Loader = std::function<Result<SlotCacheEntry<T>>(std::size_t)>;

    explicit AsyncLruCache(std::size_t slots, std::uint64_t budget_bytes)
        : states_(slots), budget_(budget_bytes) {
        if (!slots) throw std::invalid_argument("slot cache requires at least one slot");
    }
    AsyncLruCache(const AsyncLruCache&) = delete;
    AsyncLruCache& operator=(const AsyncLruCache&) = delete;

    void set_loader(Loader loader) {
        if (pending_.valid()) throw std::logic_error("cannot replace loader while warmup is pending");
        loader_ = std::move(loader);
    }

    void request(std::size_t slot) {
        auto& state = at(slot);
        if (state.value) {
            state.desired = false;
            touch(state);
            return;
        }
        state.desired = true;
        state.error.clear();
        touch(state);
        start_next();
    }

    void request_all() {
        for (std::size_t slot = 0; slot < states_.size(); ++slot) request(slot);
    }

    void set_active(std::size_t slot) {
        at(slot);
        if (active_ && *active_ != slot) states_[*active_].pinned = false;
        active_ = slot;
        states_[0].pinned = true; // Keep the default appearance available for fallback.
        states_[slot].pinned = true;
        touch(states_[slot]);
    }

    bool ready(std::size_t slot) const { return static_cast<bool>(at(slot).value); }

    std::shared_ptr<const T> get(std::size_t slot) {
        auto& state = at(slot);
        touch(state);
        if (state.value) return state.value;
        if (slot != 0 && states_[0].value) {
            ++fallbacks_;
            touch(states_[0]);
            return states_[0].value;
        }
        return {};
    }

    const std::string& error(std::size_t slot) const { return at(slot).error; }
    bool busy() const { return pending_.valid(); }
    std::uint64_t bytes() const { return bytes_; }
    std::size_t resident_count() const { return resident_count_; }
    std::uint64_t evictions() const { return evictions_; }
    std::uint64_t fallbacks() const { return fallbacks_; }
    std::uint64_t completed_loads() const { return completed_loads_; }

    bool poll() {
        if (!pending_.valid() || pending_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return false;
        Result<SlotCacheEntry<T>> result;
        try {
            result = pending_.get();
        } catch (const std::exception& error) {
            result = {false, {}, error.what()};
        }
        const auto slot = *pending_slot_;
        pending_slot_.reset();
        auto& state = states_[slot];
        state.desired = false;
        if (!result.ok) {
            state.error = result.error;
            start_next();
            return true;
        }
        auto& entry = result.value;
        if (!entry.value || entry.bytes > budget_) {
            state.error = "warmup entry is empty or exceeds the slot cache budget";
        } else {
            std::uint64_t pinned = 0;
            for (std::size_t i = 0; i < states_.size(); ++i)
                if (i != slot && states_[i].value && states_[i].pinned) pinned += states_[i].bytes;
            if (pinned <= budget_ - entry.bytes && make_room(entry.bytes, slot)) {
                if (state.value) {
                    bytes_ -= state.bytes;
                    --resident_count_;
                }
                state.value = std::move(entry.value);
                state.bytes = entry.bytes;
                bytes_ += entry.bytes;
                ++resident_count_;
                touch(state);
                ++completed_loads_;
            } else {
                state.error = "not enough unpinned slot cache budget";
            }
        }
        start_next();
        return true;
    }

private:
    struct State {
        std::shared_ptr<const T> value;
        std::uint64_t bytes = 0;
        std::uint64_t last_used = 0;
        bool desired = false;
        bool pinned = false;
        std::string error;
    };

    State& at(std::size_t slot) {
        if (slot >= states_.size()) throw std::out_of_range("slot cache index out of range");
        return states_[slot];
    }
    const State& at(std::size_t slot) const {
        if (slot >= states_.size()) throw std::out_of_range("slot cache index out of range");
        return states_[slot];
    }
    void touch(State& state) { state.last_used = ++tick_; }

    void start_next() {
        if (pending_.valid() || !loader_) return;
        std::optional<std::size_t> next;
        for (std::size_t slot = 0; slot < states_.size(); ++slot) {
            if (!states_[slot].desired || states_[slot].value) continue;
            if (!next || states_[slot].last_used < states_[*next].last_used) next = slot;
        }
        if (!next) return;
        pending_slot_ = next;
        pending_ = std::async(std::launch::async, [this, slot = *next] { return loader_(slot); });
    }

    bool make_room(std::uint64_t incoming, std::size_t keep) {
        while (incoming > budget_ - bytes_) {
            std::optional<std::size_t> victim;
            for (std::size_t slot = 0; slot < states_.size(); ++slot) {
                auto& state = states_[slot];
                if (slot == keep || !state.value || state.pinned) continue;
                if (!victim || state.last_used < states_[*victim].last_used) victim = slot;
            }
            if (!victim) return false;
            auto& state = states_[*victim];
            bytes_ -= state.bytes;
            --resident_count_;
            state.value.reset();
            state.bytes = 0;
            ++evictions_;
        }
        return true;
    }

    std::vector<State> states_;
    std::uint64_t budget_ = 0, bytes_ = 0, tick_ = 0;
    std::uint64_t evictions_ = 0, fallbacks_ = 0, completed_loads_ = 0;
    std::size_t resident_count_ = 0;
    std::optional<std::size_t> active_, pending_slot_;
    Loader loader_;
    std::future<Result<SlotCacheEntry<T>>> pending_;
};

} // namespace apmod
