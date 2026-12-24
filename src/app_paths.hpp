#pragma once

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>

namespace apmod::detail {

inline std::filesystem::path env_path(const char* name) {
#ifdef _MSC_VER
    wchar_t* buf = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&buf, &len, std::filesystem::path(name).c_str()) != 0 || !buf) return {};
    std::filesystem::path val(buf);
    std::free(buf);
    return val;
#else
#ifdef _WIN32
    const auto* val = _wgetenv(std::filesystem::path(name).c_str());
#else
    const auto* val = std::getenv(name);
#endif
    return val ? std::filesystem::path(val) : std::filesystem::path{};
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
