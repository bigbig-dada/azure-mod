#pragma once

#include "apmod/types.hpp"

#include <filesystem>
#include <cstddef>
#include <cstdint>

namespace apmod {

struct ZipLimits {
    std::size_t max_files = 4096;
    std::uint64_t max_total_bytes = 512ULL * 1024 * 1024;
    std::uint64_t max_archive_bytes = 576ULL * 1024 * 1024;
};

// Extracts a ZIP into an existing empty directory. Stored and raw-DEFLATE
// entries are supported; encrypted, ZIP64, linked and unsafe paths are rejected.
Status extract_zip_archive(const std::filesystem::path& archive,
                           const std::filesystem::path& destination,
                           ZipLimits limits = {});

// Extracts to a private temporary directory and reuses install_mod validation.
// Returns the installed display name; the package remains disabled.
Result<std::string> install_mod_zip(const std::filesystem::path& mods_dir,
                                    const std::filesystem::path& archive);

} // namespace apmod
