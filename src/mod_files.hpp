#pragma once

#include "apmod/types.hpp"

#include <optional>

namespace apmod::detail {

std::filesystem::path existing_path(const std::filesystem::path& path, std::error_code& ec);
Result<std::filesystem::path> external_directory(const std::filesystem::path& root, std::filesystem::path dir);
bool is_link(const std::filesystem::path& path, std::error_code& ec);
Result<ParsedIni> read_ini(const std::filesystem::path& root, const std::filesystem::path& relative,
                           const std::string& mod_name);
Status validate_resources(const std::filesystem::path& root, const ParsedIni& doc);
Result<std::filesystem::path> mod_root(const std::filesystem::path& path);
Result<std::vector<std::filesystem::path>> active_ini_files(const std::filesystem::path& root);
std::optional<DiagnosticCode> resolve_resource(const std::filesystem::path& root,
                                               const std::filesystem::path& ini_dir,
                                               std::string name, std::filesystem::path& resolved,
                                               std::uintmax_t* size = nullptr);
const char* resource_error(DiagnosticCode issue);

} // namespace apmod::detail
