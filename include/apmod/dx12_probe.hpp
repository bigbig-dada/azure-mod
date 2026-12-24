#pragma once

#include "apmod/resident.hpp"
#include "apmod/types.hpp"

#include <cstdint>
#include <string>

namespace apmod {

struct Dx12Report {
    std::string adapter;
    double gpu_ms = 0;
    std::uint32_t first_rgba = 0, second_rgba = 0;
};

Result<Dx12Report> probe_dx12(const ResidentSet& set, std::uint32_t iterations, bool warp);

} // namespace apmod
