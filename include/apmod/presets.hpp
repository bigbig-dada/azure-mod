#pragma once

#include "apmod/types.hpp"

namespace apmod {

struct ModChange {
    std::string from;
    std::string to;
};

Result<std::vector<std::string>> list_presets(const std::filesystem::path& mods_dir);
Status save_preset(const std::filesystem::path& mods_dir, const std::string& name);
Result<std::vector<ModChange>> apply_preset(const std::filesystem::path& mods_dir,
                                            const std::string& name,
                                            bool dry_run = false);
Result<std::vector<ModChange>> undo_preset(const std::filesystem::path& mods_dir,
                                           bool dry_run = false);

} // namespace apmod
