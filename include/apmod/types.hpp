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
    std::string index_count{};
    bool static_match = true;
};

struct ResourceRef {
    std::string section;
    std::string filename;
};

struct KeybindEntry {
    std::string section;
    std::string key;
    std::string back;
    std::string type;
};

struct ConstantVar {
    std::string name;
    std::string default_value;
    bool is_persist = false;
};

struct ParsedIni {
    std::string rel_ini;
    std::vector<OverrideEntry> overrides;
    std::vector<ResourceRef> resources;
    std::vector<KeybindEntry> keybinds;
    std::vector<ConstantVar> constants;
    std::vector<std::string> duplicate_resources;
};

struct HashMeta {
    std::string hash;
    std::string target;
    std::string part;
    std::string category;
    bool deprecated = false;
    std::string note;
};

enum class DiagnosticSeverity {
    Info,
    Warning,
    Error,
};

enum class DiagnosticCode {
    EmptyMod,
    NoOverrides,
    MissingResource,
    EmptyResource,
    UnsafeResourcePath,
    InvalidHash,
    DuplicateResource,
    OutdatedHash,
    HashConflict,
};

struct Diagnostic {
    DiagnosticSeverity severity = DiagnosticSeverity::Info;
    DiagnosticCode code = DiagnosticCode::EmptyMod;
    std::string mod_name;
    std::string rel_ini;
    std::string subject; // section, hash, or resource path
    std::string message;
};

enum class ModHealth {
    Healthy,
    Warning,
    Error,
};

struct Conflict {
    std::string hash;
    OverrideEntry a;
    OverrideEntry b;
};

struct IndexedMod {
    ModInfo info;
    std::vector<ParsedIni> inis;
    std::string primary_target;
    std::string category;
    std::vector<std::string> targets;
    std::vector<Diagnostic> diagnostics;
    ModHealth health = ModHealth::Healthy;
};

struct IndexStats {
    int total_mods = 0;
    int enabled_mods = 0;
    int ini_files = 0;
    int cache_hits = 0;
    int cache_misses = 0;
    int error_count = 0;
    int warning_count = 0;
    bool cache_loaded = false;
    bool cache_saved = false;
};

struct LibraryIndex {
    std::vector<IndexedMod> mods;
    std::vector<Conflict> conflicts;
    IndexStats stats;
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
