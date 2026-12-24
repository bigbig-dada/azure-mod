#include "apmod/mod_store.hpp"
#include "apmod/conflict_checker.hpp"
#include "mod_rename.hpp"
#include "text_util.hpp"

#include <algorithm>

namespace fs = std::filesystem;

namespace apmod {

bool is_disabled_name(const std::string& name) {
    return detail::starts_with_ci(name, "disabled");
}

std::string strip_disabled_prefix(const std::string& name) {
    if (detail::starts_with_ci(name, "disabled_")) return name.substr(9);
    if (detail::starts_with_ci(name, "disabled")) return name.substr(8);
    return name;
}

bool is_safe_name(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    return name.find_first_of("/\\:") == std::string::npos && name.find('\0') == std::string::npos;
}

// shortcut: manages top-level mod directories only (ignores dot-dirs and loose root .ini files);
// upgrade if loose root .ini mods need management.
Result<std::vector<ModInfo>> list_mods(const fs::path& mods_dir) {
    std::error_code ec;
    if (!fs::is_directory(mods_dir, ec)) {
        return {false, {}, "mods_dir is not a directory: " + mods_dir.u8string()};
    }

    std::vector<ModInfo> mods;
    fs::directory_iterator it(mods_dir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto& entry = *it;
        if (!entry.is_directory(ec)) {
            if (ec && ec != std::errc::no_such_file_or_directory) break;
            continue;
        }
        std::string name = entry.path().filename().u8string();
        if (!name.empty() && name.front() == '.') continue;
        bool enabled = !is_disabled_name(name);
        std::string display = enabled ? name : strip_disabled_prefix(name);
        mods.push_back({name, display, entry.path(), enabled});
    }
    if (ec) {
        return {false, {}, "cannot read directory: " + ec.message()};
    }

    std::sort(mods.begin(), mods.end(), [](const ModInfo& a, const ModInfo& b) {
        return a.name < b.name;
    });
    return {true, std::move(mods), ""};
}

Result<ModInfo> resolve_mod(const std::vector<ModInfo>& mods, const std::string& name) {
    if (!is_safe_name(name) || name.front() == '.') return {false, {}, "invalid mod name: " + name};
    const ModInfo* match = nullptr;
    bool ambiguous = false;
    for (const auto& mod : mods) {
        if (mod.name == name) return {true, mod, {}};
        if (mod.display_name != name) continue;
        ambiguous = match != nullptr;
        match = &mod;
    }
    if (ambiguous) return {false, {}, "ambiguous mod name: " + name};
    if (!match) return {false, {}, "mod not found: " + name};
    return {true, *match, {}};
}

Status set_mod_enabled(const fs::path& mods_dir, const std::string& name, bool enable, SwitchOptions options) {
    auto mods = list_mods(mods_dir);
    if (!mods.ok) return {false, mods.error};
    auto selected = resolve_mod(mods.value, name);
    if (!selected.ok) return {false, selected.error};
    const auto& mod = selected.value;
    if (enable && options.check) {
        for (auto& candidate : mods.value) {
            if (candidate.name == mod.name) candidate.enabled = true;
        }
        auto status = validate_selection(mods.value);
        if (!status.ok) return status;
    }
    if (mod.enabled == enable) {
        return {true, (enable ? "Already enabled: " : "Already disabled: ") + mod.name};
    }
    const auto target = enable ? mod.display_name : "DISABLED_" + mod.name;
    if (!is_safe_name(target) || target.front() == '.' || (enable && is_disabled_name(target))) {
        return {false, "cannot derive target name from: " + mod.name};
    }
    return detail::safe_rename(mod.path, mods_dir / fs::u8path(target),
                               (enable ? "Enabled: " : "Disabled: ") + target, options.dry_run);
}

} // namespace apmod
