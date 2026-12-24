#pragma once

#include "apmod/types.hpp"

#include <atomic>
#include <istream>

namespace apmod::detail {

std::string sha256(std::istream& in, const std::atomic_bool* stop = nullptr);
Status write_snapshot(const std::filesystem::path& mods_dir, const std::filesystem::path& file,
                      const std::string& tag, const std::string& contents);
Result<std::string> read_snapshot(const std::filesystem::path& file, const std::string& tag,
                                  std::string* checksum = nullptr);

} // namespace apmod::detail
