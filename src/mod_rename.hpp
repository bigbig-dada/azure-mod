#pragma once

#include "apmod/types.hpp"

namespace apmod::detail {

Status rename_new(const std::filesystem::path& src, const std::filesystem::path& dst);

inline Status check_available(const std::filesystem::path& dst) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto target = fs::symlink_status(dst, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return {false, "cannot inspect target: " + ec.message()};
    }
    if (fs::exists(target)) {
        return {false, "target already exists: " + dst.filename().u8string()};
    }
    return {true, {}};
}

inline Status safe_rename(const std::filesystem::path& src, const std::filesystem::path& dst,
                          const std::string& ok_msg, bool dry_run = false) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        return {false, "mod not found: " + src.filename().u8string()};
    }
    auto available = check_available(dst);
    if (!available.ok) return available;
    if (!dry_run) {
        auto moved = rename_new(src, dst);
        if (!moved.ok) return moved;
    }
    return {true, ok_msg};
}

} // namespace apmod::detail
