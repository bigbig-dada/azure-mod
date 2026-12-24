#pragma once

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>

namespace apmod::detail {

inline std::string get_env_string(const char* name) {
#ifdef _MSC_VER
    char* buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || !buf) return "";
    std::string val(buf);
    std::free(buf);
    return val;
#else
    const char* val = std::getenv(name);
    return val ? std::string(val) : "";
#endif
}

inline std::string library_id(const std::filesystem::path& mods_dir) {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(mods_dir, ec);
    auto key = (ec ? mods_dir.lexically_normal() : canonical).generic_u8string();
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : key) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << hash;
    return oss.str();
}

} // namespace apmod::detail
