#pragma once

#include "apmod/types.hpp"

namespace apmod::detail {

inline Status safe_rename(const std::filesystem::path& src, const std::filesystem::path& dst,
                          const std::string& ok_msg, bool dry_run = false) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        return {false, "mod not found: " + src.filename().u8string()};
    }
    auto target = fs::symlink_status(dst, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return {false, "cannot inspect target: " + ec.message()};
    }
    if (fs::exists(target)) {
        return {false, "target already exists: " + dst.filename().u8string()};
    }
    if (!dry_run) {
        fs::rename(src, dst, ec);
        if (ec) return {false, "rename failed: " + ec.message()};
    }
    return {true, ok_msg};
}

} // namespace apmod::detail
