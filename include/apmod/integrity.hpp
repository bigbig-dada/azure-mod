#pragma once

#include "apmod/types.hpp"

#include <atomic>

namespace apmod {

struct IntegrityProgress {
    std::atomic_size_t files{0};
    std::atomic_bool stop{false};
};

struct IntegrityReport {
    std::size_t files = 0;
    std::vector<std::string> added, modified, missing;

    bool matches() const { return added.empty() && modified.empty() && missing.empty(); }
};

Result<std::size_t> save_integrity(const std::filesystem::path& mods_dir, const std::filesystem::path& file,
                                   IntegrityProgress* progress = nullptr);
Result<IntegrityReport> check_integrity(const std::filesystem::path& mods_dir, const std::filesystem::path& file,
                                        IntegrityProgress* progress = nullptr);

} // namespace apmod
