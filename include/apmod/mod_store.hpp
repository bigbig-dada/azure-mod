#pragma once

#include "apmod/types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace apmod {

bool is_disabled_name(const std::string& name);
std::string strip_disabled_prefix(const std::string& name);
bool is_safe_name(const std::string& name);

Result<std::vector<ModInfo>> list_mods(const std::filesystem::path& mods_dir);
Status set_mod_enabled(const std::filesystem::path& mods_dir,
                       const std::string& name,
                       bool enable);

} // namespace apmod
