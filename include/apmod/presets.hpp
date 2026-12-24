#pragma once

#include "apmod/types.hpp"

namespace apmod {

struct ModChange {
    std::string from;
    std::string to;
};

struct PresetSwitchOptions {
    bool dry_run = false;
    bool check_undo = false;
    const std::vector<ModChange>* expected = nullptr;
};

Result<std::vector<std::string>> list_presets(const std::filesystem::path& mods_dir, bool* can_undo = nullptr);
Status save_preset(const std::filesystem::path& mods_dir, const std::string& name, bool replace = true);
Status backup_presets(const std::filesystem::path& mods_dir, const std::filesystem::path& file);

struct PresetRestorePlan {
    std::vector<std::string> added, replaced, unchanged, kept;
    std::filesystem::path library, damaged_copy;
    std::string backup_digest, local_digest;
};

struct PresetRestoreOptions {
    bool replace = false;
    bool dry_run = false;
    const PresetRestorePlan* expected = nullptr;
};

Result<PresetRestorePlan> restore_presets(const std::filesystem::path& mods_dir,
                                          const std::filesystem::path& file,
                                          PresetRestoreOptions options = {});
Result<std::vector<ModChange>> apply_preset(const std::filesystem::path& mods_dir,
                                            const std::string& name,
                                            PresetSwitchOptions options = {});
Result<std::vector<ModChange>> undo_preset(const std::filesystem::path& mods_dir,
                                           PresetSwitchOptions options = {});

} // namespace apmod
