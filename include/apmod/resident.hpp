#pragma once

#include "apmod/dds.hpp"
#include "apmod/draw_matcher.hpp"
#include "apmod/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace apmod {

struct ResidentAsset {
    std::filesystem::path path;
    std::vector<std::uint8_t> bytes;
    std::optional<DdsImage> dds;
};

struct PreparedMod {
    std::string name;
    std::vector<std::size_t> assets;
};

struct ResidentSet {
    std::vector<ResidentAsset> assets;
    std::vector<PreparedMod> mods;
    std::uint64_t total_bytes = 0;
    std::vector<DrawRule> draw_rules{};
    std::size_t skipped_overrides = 0;

    const PreparedMod* select(std::size_t slot) const noexcept {
        return slot < mods.size() ? &mods[slot] : nullptr;
    }
};

Result<ResidentSet> preload_mods(const std::filesystem::path& mods_dir,
                                const std::vector<std::string>& names,
                                std::uint64_t budget_bytes);

} // namespace apmod
