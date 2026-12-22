#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace apmod {

struct ModInfo {
    std::string name;         // Actual folder name on disk (may start with DISABLED_)
    std::string display_name; // Name with DISABLED prefix stripped
    std::filesystem::path path;
    bool enabled = true;
};

struct OverrideEntry {
    std::string mod_name;
    std::string rel_ini;
    std::string section;
    std::string hash;
    std::string first_index;
};

struct Conflict {
    std::string hash;
    OverrideEntry a;
    OverrideEntry b;
};

struct CheckReport {
    int enabled_mods = 0;
    int ini_files = 0;
    std::vector<Conflict> conflicts;
};

struct Status {
    bool ok = false;
    std::string message;
};

template <typename T>
struct Result {
    bool ok = false;
    T value{};
    std::string error;
};

} // namespace apmod
