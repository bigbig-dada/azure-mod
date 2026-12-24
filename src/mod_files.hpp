#pragma once

#include "apmod/types.hpp"

#include <optional>

namespace apmod::detail {

Result<std::filesystem::path> mod_root(const std::filesystem::path& path);
Result<std::vector<std::filesystem::path>> active_ini_files(const std::filesystem::path& root);
std::optional<DiagnosticCode> resolve_resource(const std::filesystem::path& root,
                                               const std::filesystem::path& ini_dir,
                                               std::string name, std::filesystem::path& resolved);

} // namespace apmod::detail
