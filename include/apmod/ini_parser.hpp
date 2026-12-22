#pragma once

#include "apmod/types.hpp"

#include <filesystem>
#include <istream>
#include <string>
#include <vector>

namespace apmod {

// Parses [TextureOverride*] and [ShaderOverride*] sections from a text stream.
std::vector<OverrideEntry> parse_ini_stream(std::istream& in,
                                            const std::string& mod_name,
                                            const std::string& rel_ini);

// Opens ini_path and parses override entries relative to mod_root.
std::vector<OverrideEntry> parse_ini_file(const std::filesystem::path& ini_path,
                                          const std::string& mod_name,
                                          const std::filesystem::path& mod_root);

} // namespace apmod
