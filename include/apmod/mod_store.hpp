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
Result<ModInfo> resolve_mod(const std::vector<ModInfo>& mods, const std::string& name);

struct SwitchOptions {
    bool dry_run = false;
    bool check = false;
};

Status set_mod_enabled(const std::filesystem::path& mods_dir, const std::string& name,
                       bool enable, SwitchOptions options = {});
Status install_mod(const std::filesystem::path& mods_dir, const std::filesystem::path& source,
                   bool dry_run = false);
Status uninstall_mod(const std::filesystem::path& mods_dir, const std::string& name, bool dry_run = false);
Result<std::vector<std::string>> list_removed_mods(const std::filesystem::path& mods_dir);
Status restore_mod(const std::filesystem::path& mods_dir, const std::string& name, bool dry_run = false);

} // namespace apmod
