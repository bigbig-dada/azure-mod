#include "apmod/draw_matcher.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace apmod {
namespace {

int specificity(const DrawRule& rule) noexcept {
    return rule.first_index.has_value() + rule.index_count.has_value();
}

std::uint64_t mixed_key(DrawKey key) noexcept {
    const auto range = (std::uint64_t{key.first_index} << 32) | key.index_count;
    auto x = key.hash * 0x9e3779b97f4a7c15ULL + range * 0xd6e8feb86659fd93ULL;
    x ^= x >> 32;
    return x * 0xbf58476d1ce4e5b9ULL;
}

} // namespace

std::optional<std::uint64_t> parse_draw_hash(std::string_view text) noexcept {
    if (text.size() != 8 && text.size() != 16) return std::nullopt;
    std::uint64_t hash;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, hash, 16);
    if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
    return hash;
}

std::optional<std::uint32_t> parse_draw_index(std::string_view text) noexcept {
    if (text.empty()) return std::nullopt;
    std::uint32_t index;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, index);
    if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
    return index;
}

std::optional<DrawKey> parse_draw_key(std::string_view hash, std::string_view first,
                                      std::string_view count) noexcept {
    const auto h = parse_draw_hash(hash);
    const auto start = parse_draw_index(first);
    const auto length = parse_draw_index(count);
    if (!h || !start || !length) return std::nullopt;
    return DrawKey{*h, *start, *length};
}

void DrawMatcher::reset(std::vector<DrawRule> rules) {
    // Each hash occupies one contiguous run; ties retain declaration order.
    std::stable_sort(rules.begin(), rules.end(), [](const DrawRule& a, const DrawRule& b) {
        return a.hash != b.hash ? a.hash < b.hash : specificity(a) > specificity(b);
    });
    decltype(starts_) starts;
    for (std::size_t i = 0; i < rules.size(); ++i) {
        if (i == 0 || rules[i].hash != rules[i - 1].hash) starts.emplace(rules[i].hash, i);
    }
    rules_ = std::move(rules);
    starts_ = std::move(starts);
    cache_.fill({});
    stats_ = {};
}

std::optional<std::size_t> DrawMatcher::match(DrawKey key) noexcept {
    auto& entry = cache_[(mixed_key(key) >> 32) % cache_.size()];
    if (entry.state != State::empty && entry.key.hash == key.hash &&
        entry.key.first_index == key.first_index && entry.key.index_count == key.index_count) {
        if (entry.state == State::negative) {
            ++stats_.negative_hits;
            return std::nullopt;
        }
        ++stats_.hits;
        return entry.slot;
    }

    ++stats_.misses;
    const auto start = starts_.find(key.hash);
    if (start != starts_.end()) {
        for (auto i = start->second; i < rules_.size() && rules_[i].hash == key.hash; ++i) {
            const auto& rule = rules_[i];
            ++stats_.candidates;
            if (rule.first_index && *rule.first_index != key.first_index) continue;
            if (rule.index_count && *rule.index_count != key.index_count) continue;
            entry = {key, rule.slot, State::positive};
            return rule.slot;
        }
    }
    entry = {key, 0, State::negative};
    return std::nullopt;
}

} // namespace apmod
