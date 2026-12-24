#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace apmod {

std::optional<std::uint64_t> parse_draw_hash(std::string_view text) noexcept;
std::optional<std::uint32_t> parse_draw_index(std::string_view text) noexcept;

struct DrawKey {
    std::uint64_t hash;
    std::uint32_t first_index;
    std::uint32_t index_count;
};

std::optional<DrawKey> parse_draw_key(std::string_view hash, std::string_view first,
                                      std::string_view count) noexcept;

struct DrawRule {
    std::uint64_t hash;
    std::optional<std::uint32_t> first_index;
    std::optional<std::uint32_t> index_count;
    std::size_t slot;
};

struct DrawStats {
    std::uint64_t hits = 0;
    std::uint64_t negative_hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t candidates = 0;
};

// Single-threaded. Reset starts a new cache and statistics interval.
class DrawMatcher {
public:
    void reset(std::vector<DrawRule> rules);
    std::optional<std::size_t> match(DrawKey key) noexcept;
    const DrawStats& stats() const noexcept { return stats_; }

private:
    enum class State : std::uint8_t { empty, positive, negative };
    struct CacheEntry {
        DrawKey key;
        std::size_t slot;
        State state;
    };

    std::vector<DrawRule> rules_;
    std::unordered_map<std::uint64_t, std::size_t> starts_;
    std::array<CacheEntry, 128> cache_{};
    DrawStats stats_;
};

} // namespace apmod
