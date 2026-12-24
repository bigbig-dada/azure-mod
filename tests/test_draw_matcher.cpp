#include "apmod/draw_matcher.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>

namespace {

using apmod::DrawKey;
using apmod::DrawMatcher;
using apmod::DrawRule;
using std::nullopt;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] " #cond "\n"; \
            std::exit(EXIT_FAILURE);                                                   \
        }                                                                              \
    } while (false)

std::optional<std::size_t> naive(const std::vector<DrawRule>& rules, DrawKey key) {
    int best = -1;
    std::optional<std::size_t> result;
    for (const auto& rule : rules) {
        if (rule.hash != key.hash || rule.first_index.value_or(key.first_index) != key.first_index ||
            rule.index_count.value_or(key.index_count) != key.index_count) continue;
        const int score = (rule.first_index ? 1 : 0) + (rule.index_count ? 1 : 0);
        if (score > best) {
            best = score;
            result = rule.slot;
        }
    }
    return result;
}

void check_stats(const DrawMatcher& matcher, std::uint64_t hits, std::uint64_t negative,
                 std::uint64_t misses, std::uint64_t candidates) {
    const auto& s = matcher.stats();
    CHECK(s.hits == hits && s.negative_hits == negative);
    CHECK(s.misses == misses && s.candidates == candidates);
}

void test_reload_and_stats() {
    DrawMatcher matcher;
    const DrawKey zero{};
    const DrawKey other{0, 1, 0};
    CHECK(!matcher.match(zero));
    CHECK(!matcher.match(zero));
    check_stats(matcher, 0, 1, 1, 0);

    matcher.reset({{1, {}, {}, 1}, {0, 0, 0, 0}, {0, {}, 2, 3}});
    check_stats(matcher, 0, 0, 0, 0);
    CHECK(matcher.match(zero) == 0);
    CHECK(matcher.match(zero) == 0);
    check_stats(matcher, 1, 0, 1, 1);
    CHECK(!matcher.match(other));
    CHECK(!matcher.match(other));
    check_stats(matcher, 1, 1, 2, 3);
    CHECK(!matcher.match({2, 0, 0}));
    check_stats(matcher, 1, 1, 3, 3);

    matcher.reset({{0, {}, {}, 42}});
    check_stats(matcher, 0, 0, 0, 0);
    CHECK(matcher.match(zero) == 42);
    CHECK(matcher.match(other) == 42);
    check_stats(matcher, 0, 0, 2, 2);
    matcher.reset({});
    check_stats(matcher, 0, 0, 0, 0);
    CHECK(!matcher.match(other));
    check_stats(matcher, 0, 0, 1, 0);
}

void test_precedence() {
    DrawMatcher matcher;
    constexpr auto max_slot = std::numeric_limits<std::size_t>::max();
    matcher.reset({{7, {}, {}, 1}, {7, {}, 0, 2}, {8, 0, {}, 3}, {7, 0, {}, 4},
                   {7, 0, 2, max_slot}, {7, 0, 2, 6}, {8, {}, 0, 7}, {7, {}, {}, 8}});
    CHECK(matcher.match({7, 0, 2}) == max_slot);
    CHECK(matcher.match({7, 0, 2}) == max_slot);
    CHECK(matcher.match({7, 0, 0}) == 2);
    CHECK(matcher.match({8, 0, 0}) == 3);
    CHECK(matcher.match({7, 0, 1}) == 4);
    CHECK(matcher.match({7, 1, 1}) == 1);
}

void test_collisions() {
    // Vary just one field at a time, with more distinct keys than cache slots.
    for (int field = 0; field < 3; ++field) {
        const auto key = [field](std::uint32_t i) -> DrawKey {
            return {field == 0 ? std::uint64_t{i} << 48 : 0,
                    field == 1 ? i << 20 : 0, field == 2 ? i << 20 : 0};
        };
        DrawMatcher matcher;
        std::vector<DrawRule> rules;
        for (std::uint32_t i = 0; i < 1024; i += 2) {
            const auto k = key(i);
            rules.push_back({k.hash, k.first_index, k.index_count, i});
        }
        matcher.reset(rules);
        for (std::uint32_t i = 0; i < 1024; ++i) {
            const auto expected = naive(rules, key(i));
            CHECK(matcher.match(key(i)) == expected);
            CHECK(matcher.match(key(i)) == expected);
        }
        const auto& stats = matcher.stats();
        CHECK(stats.misses == 1024 && stats.hits == 512 && stats.negative_hits == 512);
        if (field == 0) CHECK(stats.candidates == 512);
    }
}

void test_against_naive() {
    std::mt19937 rng(12345);
    const auto condition = [&]() -> std::optional<std::uint32_t> {
        if (rng() % 3 == 0) return nullopt;
        return rng() % 8;
    };
    DrawMatcher matcher;
    for (int round = 0; round < 4; ++round) {
        std::vector<DrawRule> rules;
        for (std::size_t i = 0; i < 512; ++i) {
            rules.push_back({rng() % 48, condition(), condition(), i});
        }
        matcher.reset(rules);
        for (std::uint64_t h = 0; h < 64; ++h) {
            for (std::uint32_t i = 0; i < 64; ++i) {
                const DrawKey key{h, i / 8, i % 8};
                CHECK(matcher.match(key) == naive(rules, key));
            }
        }
    }
}

} // namespace

int main() {
    test_reload_and_stats();
    test_precedence();
    test_collisions();
    test_against_naive();
}
