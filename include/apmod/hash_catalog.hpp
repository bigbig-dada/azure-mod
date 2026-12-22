#pragma once

#include "apmod/types.hpp"

#include <filesystem>
#include <istream>
#include <string>
#include <unordered_map>

namespace apmod {

struct HashCatalog {
    std::unordered_map<std::string, HashMeta> entries;

    const HashMeta* find(const std::string& hash) const;
};

// Loads pipe-delimited catalog rows:
//   hash | target [| part [| category [| active | deprecated[:note]]]]
// Lines starting with '#' or ';' are ignored.
Status merge_hash_catalog_stream(HashCatalog& catalog, std::istream& in);
Result<HashCatalog> load_hash_catalog_stream(std::istream& in);
Result<HashCatalog> load_hash_catalog_file(const std::filesystem::path& path);

} // namespace apmod
