#pragma once

#include "apmod/types.hpp"

#include <cstddef>

namespace apmod {

struct Direct3DVersion {
    int major = 0;
    std::size_t line = 0;
};

Result<Direct3DVersion> detect_direct3d(const std::filesystem::path& player_log);

} // namespace apmod
