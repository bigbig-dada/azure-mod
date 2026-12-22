#pragma once

#include "apmod/hash_catalog.hpp"
#include "apmod/types.hpp"

#include <filesystem>

namespace apmod {

struct IndexOptions {
    const HashCatalog* catalog = nullptr;
    std::filesystem::path cache_path; // Empty disables disk caching
    bool use_cache = true;            // False forces re-parse while still updating cache_path
};

// Returns an OS user-cache path outside mods_dir (e.g. ~/.cache/apmod or %LOCALAPPDATA%/apmod/cache).
std::filesystem::path default_cache_path(const std::filesystem::path& mods_dir);

// Scans all mods (enabled + disabled), applies incremental INI caching, optional HashCatalog
// auto-categorization, cross-mod conflict detection, and per-mod health diagnostics.
Result<LibraryIndex> index_mods_dir(const std::filesystem::path& mods_dir,
                                    const IndexOptions& options = {});

const char* to_string(DiagnosticSeverity severity);
const char* to_string(DiagnosticCode code);
const char* to_string(ModHealth health);

} // namespace apmod
