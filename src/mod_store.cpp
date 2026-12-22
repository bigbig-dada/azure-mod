#include "apmod/mod_store.hpp"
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
    return name.find('/') == std::string::npos && name.find('\\') == std::string::npos;
}

static Status safe_rename(const fs::path& src, const fs::path& dst, const std::string& ok_msg) {
    std::error_code ec;
    if (fs::exists(dst, ec)) {
        return {false, "target already exists: " + dst.filename().string()};
    }
    if (ec) {
        return {false, "cannot inspect target: " + ec.message()};
    }
    fs::rename(src, dst, ec);
    if (ec) {
        return {false, "rename failed: " + ec.message()};
    }
    return {true, ok_msg};
}

// shortcut: manages top-level mod directories only (ignores dot-dirs and loose root .ini files);
// upgrade if loose root .ini mods need management.
Result<std::vector<ModInfo>> list_mods(const fs::path& mods_dir) {
    std::error_code ec;
    if (!fs::is_directory(mods_dir, ec)) {
        return {false, {}, "mods_dir is not a directory: " + mods_dir.string()};
    }

    std::vector<ModInfo> mods;
    for (const auto& entry : fs::directory_iterator(mods_dir, ec)) {
        if (!entry.is_directory(ec)) continue;
        std::string name = entry.path().filename().string();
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

Status set_mod_enabled(const fs::path& mods_dir, const std::string& name, bool enable) {
    std::error_code ec;
    if (!fs::is_directory(mods_dir, ec)) {
        return {false, "mods_dir is not a directory: " + mods_dir.string()};
    }
    if (!is_safe_name(name)) {
        return {false, "invalid mod name: " + name};
    }

    fs::path direct = mods_dir / name;
    fs::path prefixed = mods_dir / ("DISABLED_" + name);

    if (enable) {
        if (fs::is_directory(direct, ec)) {
            if (!is_disabled_name(name)) {
                return {true, "Already enabled: " + name};
            }
            std::string target = strip_disabled_prefix(name);
            if (!is_safe_name(target)) {
                return {false, "cannot derive target name from: " + name};
            }
            return safe_rename(direct, mods_dir / target, "Enabled: " + target);
        }
        if (fs::is_directory(prefixed, ec)) {
            return safe_rename(prefixed, direct, "Enabled: " + name);
        }
        return {false, "mod not found: " + name};
    }

    if (fs::is_directory(direct, ec)) {
        if (is_disabled_name(name)) {
            return {true, "Already disabled: " + name};
        }
        return safe_rename(direct, prefixed, "Disabled: DISABLED_" + name);
    }
    if (fs::is_directory(prefixed, ec)) {
        return {true, "Already disabled: DISABLED_" + name};
    }
    return {false, "mod not found: " + name};
}

} // namespace apmod
