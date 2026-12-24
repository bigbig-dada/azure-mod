#include "apmod/dds.hpp"

#include <algorithm>
#include <utility>

namespace apmod {
namespace {

// Read header words and ASCII FourCCs without alignment or host endian assumptions.
template <typename Byte>
constexpr std::uint32_t le32(const Byte* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

std::uint32_t legacy_format(const std::uint8_t* pf) {
    const auto flags = le32(pf + 4);
    if (flags & 0x4) { // DDPF_FOURCC
        switch (le32(pf + 8)) {
        case le32("DXT1"): return 71;
        case le32("DXT3"): return 74;
        case le32("DXT5"): return 77;
        case le32("ATI1"):
        case le32("BC4U"): return 80;
        case le32("ATI2"):
        case le32("BC5U"): return 83;
        default: return 0;
        }
    }
    if ((flags & 0x40) && le32(pf + 12) == 32 && // DDPF_RGB
        le32(pf + 20) == 0x0000ff00 && le32(pf + 28) == 0xff000000) {
        const auto red = le32(pf + 16);
        const auto blue = le32(pf + 24);
        if (red == 0x000000ff && blue == 0x00ff0000) return 28;
        if (red == 0x00ff0000 && blue == 0x000000ff) return 87;
    }
    return 0;
}

std::size_t bytes_per_block(std::uint32_t format) {
    switch (format) {
    case 28: case 29: // RGBA8 UNORM / sRGB
    case 87: case 91: // BGRA8 UNORM / sRGB
        return 4;
    case 71: case 72: // BC1 UNORM / sRGB
    case 80:          // BC4 UNORM
        return 8;
    case 74: case 75: // BC2 UNORM / sRGB
    case 77: case 78: // BC3 UNORM / sRGB
    case 83:          // BC5 UNORM
    case 98: case 99: // BC7 UNORM / sRGB
        return 16;
    default: return 0;
    }
}

} // namespace

Result<DdsImage> parse_dds(const std::vector<std::uint8_t>& bytes) {
    std::size_t offset = 128; // Magic and DDS_HEADER.
    if (bytes.size() < offset) return {false, {}, "Truncated DDS header"};
    const auto word = [&bytes](std::size_t at) { return le32(bytes.data() + at); };
    if (word(0) != le32("DDS ") || word(4) != 124 || word(76) != 32)
        return {false, {}, "Invalid DDS magic or header size"};

    const auto flags = word(8);
    auto height = word(12);
    auto width = word(16);
    if (!width || !height || width > 16384 || height > 16384)
        return {false, {}, "Invalid DDS dimensions"};
    // Reject DDSD_DEPTH, volumes, and any cubemap or individual face bit in caps2.
    if ((flags & 0x800000) || word(24) > 1 || (word(112) & (0x200000 | 0xfe00)))
        return {false, {}, "DDS must be a single 2D texture"};

    auto mip_count = word(28);
    if (!mip_count && !(flags & 0x20000)) mip_count = 1; // No DDSD_MIPMAPCOUNT.
    std::uint32_t max_mips = 1;
    for (auto dim = std::max(width, height); dim > 1; dim /= 2) ++max_mips;
    if (!mip_count || mip_count > max_mips) return {false, {}, "Invalid DDS mip count"};

    std::uint32_t format;
    if ((word(80) & 0x4) && word(84) == le32("DX10")) {
        offset += 20;
        if (bytes.size() < offset) return {false, {}, "Truncated DDS DX10 header"};
        if (word(132) != 3 || (word(136) & 0x4) || word(140) != 1)
            return {false, {}, "DDS DX10 must be a single 2D texture"};
        format = word(128);
    } else {
        format = legacy_format(bytes.data() + 76);
    }
    const auto block_bytes = bytes_per_block(format);
    if (!block_bytes) return {false, {}, "Unsupported DDS pixel format"};
    const std::size_t block = block_bytes == 4 ? 1 : 4;

    DdsImage image{width, height, format, {}};
    image.mips.reserve(mip_count);
    for (std::uint32_t level = 0; level < mip_count; ++level) {
        const auto row_bytes = ((width + block - 1) / block) * block_bytes;
        const auto rows = (height + block - 1) / block;
        const auto size = row_bytes * rows; // At most 16384 * 16384 * 4 bytes.
        if (level == 0) {
            if ((flags & 0x8) && word(20) != row_bytes)
                return {false, {}, "Invalid DDS pitch"};
            if ((flags & 0x80000) && word(20) != size)
                return {false, {}, "Invalid DDS linear size"};
        }
        if (size > bytes.size() - offset) return {false, {}, "Truncated DDS mip data"};
        image.mips.push_back({width, height, offset, row_bytes, rows});
        offset += size;
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return {true, std::move(image), {}};
}

} // namespace apmod
