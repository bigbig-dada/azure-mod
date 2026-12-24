#pragma once

#include "apmod/types.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace apmod {

struct DdsMip {
    std::uint32_t width, height;
    std::size_t offset; // Absolute byte offset in the input vector.
    std::size_t row_bytes, rows; // Block rows for BC formats.
};

struct DdsImage {
    std::uint32_t width, height, dxgi_format;
    std::vector<DdsMip> mips;
};

Result<DdsImage> parse_dds(const std::vector<std::uint8_t>& bytes);

} // namespace apmod
