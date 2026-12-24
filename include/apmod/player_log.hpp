#pragma once

#include "apmod/types.hpp"

#include <atomic>
#include <cstddef>

namespace apmod {

struct Direct3DVersion {
    int major = 0;
    std::size_t line = 0;
};

enum class LogMode { Offline, Live };

Result<Direct3DVersion> detect_direct3d(const std::filesystem::path& player_log,
                                       LogMode mode = LogMode::Offline,
                                       const std::atomic_bool* stop = nullptr);

} // namespace apmod
