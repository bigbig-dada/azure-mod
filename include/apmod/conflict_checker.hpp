#pragma once

#include "apmod/types.hpp"

#include <filesystem>
#include <vector>

namespace apmod {

// Pure conflict check over already-parsed override entries (no disk I/O).
std::vector<Conflict> find_conflicts(const std::vector<OverrideEntry>& entries);

Result<CheckReport> check_mods(const std::vector<ModInfo>& mods);
Status validate_selection(const std::vector<ModInfo>& mods);

// Scans enabled mods in mods_dir and reports cross-mod hash conflicts.
Result<CheckReport> check_mods_dir(const std::filesystem::path& mods_dir);

} // namespace apmod
