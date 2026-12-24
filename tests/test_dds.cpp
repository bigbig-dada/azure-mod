#include "apmod/dds.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace {

using Bytes = std::vector<std::uint8_t>;
using apmod::parse_dds;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] " #cond "\n"; \
            std::exit(EXIT_FAILURE);                                                   \
        }                                                                              \
    } while (false)

void put(Bytes& bytes, std::size_t at, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

Bytes header(std::uint32_t width, std::uint32_t height, std::uint32_t levels = 1) {
    Bytes bytes(128);
    std::copy_n("DDS ", 4, bytes.begin());
    put(bytes, 4, 124);
    put(bytes, 8, levels > 1 ? 0x21007 : 0x1007);
    put(bytes, 12, height);
    put(bytes, 16, width);
    put(bytes, 28, levels);
    put(bytes, 76, 32);
    put(bytes, 108, levels > 1 ? 0x401008 : 0x1000);
    return bytes;
}

void fourcc(Bytes& bytes, const char* code) {
    put(bytes, 80, 4);
    std::copy_n(code, 4, bytes.begin() + 84);
}

void dx10(Bytes& bytes, std::uint32_t format) {
    fourcc(bytes, "DX10");
    bytes.resize(148);
    put(bytes, 128, format);
    put(bytes, 132, 3); // TEXTURE2D
    put(bytes, 140, 1);
}

bool rejected(Bytes bytes, std::size_t at, std::uint32_t value) {
    put(bytes, at, value);
    const auto result = parse_dds(bytes);
    return !result.ok && !result.error.empty() && result.value.mips.empty();
}

void check_truncation(Bytes bytes) {
    while (!bytes.empty()) {
        bytes.pop_back();
        CHECK(!parse_dds(bytes).ok);
    }
}

void check_mip(const apmod::DdsMip& actual, apmod::DdsMip expected) {
    CHECK(actual.width == expected.width && actual.height == expected.height);
    CHECK(actual.offset == expected.offset);
    CHECK(actual.row_bytes == expected.row_bytes && actual.rows == expected.rows);
}

void test_dxt1_mips() {
    auto bytes = header(9, 5, 4);
    fourcc(bytes, "DXT1");
    put(bytes, 8, 0xa1007); // DDSD_LINEARSIZE | DDSD_MIPMAPCOUNT
    put(bytes, 20, 48);
    bytes.resize(200, 0xab);
    const auto result = parse_dds(bytes);
    CHECK(result.ok && result.error.empty());
    const auto& image = result.value;
    CHECK(image.width == 9 && image.height == 5 && image.dxgi_format == 71);
    CHECK(image.mips.size() == 4);
    check_mip(image.mips[0], {9, 5, 128, 24, 2});
    check_mip(image.mips[1], {4, 2, 176, 8, 1});
    check_mip(image.mips[2], {2, 1, 184, 8, 1});
    check_mip(image.mips[3], {1, 1, 192, 8, 1});
    check_truncation(bytes);

    CHECK(rejected(bytes, 0, 0));
    CHECK(rejected(bytes, 4, 128));
    CHECK(rejected(bytes, 76, 31));
    CHECK(rejected(bytes, 12, 0));
    CHECK(rejected(bytes, 16, 16385));
    CHECK(rejected(bytes, 20, 24)); // Row pitch is not the linear size.
    CHECK(rejected(bytes, 28, 0));
    CHECK(rejected(bytes, 28, 0xffffffff));
    CHECK(rejected(bytes, 84, 0));
    CHECK(rejected(bytes, 112, 0x200)); // Cubemap
    CHECK(rejected(bytes, 112, 0x400)); // Cube face without the cube bit
    CHECK(rejected(bytes, 112, 0x200000)); // Volume
    CHECK(rejected(bytes, 24, 2));
    CHECK(rejected(bytes, 8, 0x8a1007)); // DDSD_DEPTH
    bytes.resize(208);
    CHECK(rejected(bytes, 28, 5)); // Enough bytes, but one level past 1x1.
}

void test_legacy_formats() {
    struct Case { const char* code; std::uint32_t format; std::size_t block; };
    const Case cases[] = {{"DXT3", 74, 16}, {"DXT5", 77, 16}, {"ATI1", 80, 8},
                          {"BC4U", 80, 8}, {"ATI2", 83, 16}, {"BC5U", 83, 16}};
    for (const auto& item : cases) {
        auto bytes = header(4, 4);
        fourcc(bytes, item.code);
        bytes.resize(128 + item.block);
        const auto result = parse_dds(bytes);
        CHECK(result.ok && result.value.dxgi_format == item.format);
        check_mip(result.value.mips.at(0), {4, 4, 128, item.block, 1});
    }

    auto bytes = header(16384, 1, 0); // Omitted mip count means the base level only.
    put(bytes, 8, 0x100f);
    put(bytes, 20, 65536);
    put(bytes, 80, 0x41); // DDPF_RGB | DDPF_ALPHAPIXELS
    put(bytes, 88, 32);
    put(bytes, 92, 0xff);
    put(bytes, 96, 0xff00);
    put(bytes, 100, 0xff0000);
    put(bytes, 104, 0xff000000);
    bytes.resize(128 + 65536, 0x7f);
    const auto rgba = parse_dds(bytes);
    CHECK(rgba.ok && rgba.value.dxgi_format == 28 && rgba.value.mips.size() == 1);
    check_mip(rgba.value.mips[0], {16384, 1, 128, 65536, 1});
    put(bytes, 92, 0xff0000);
    put(bytes, 100, 0xff);
    const auto bgra = parse_dds(bytes);
    CHECK(bgra.ok && bgra.value.dxgi_format == 87);
    CHECK(rejected(bytes, 88, 24));
    CHECK(rejected(bytes, 104, 0));
    CHECK(rejected(bytes, 92, 0xff));
}

void test_dx10() {
    auto bytes = header(3, 5, 3);
    dx10(bytes, 91); // BGRA8 sRGB
    put(bytes, 8, 0x2100f); // DDSD_PITCH | DDSD_MIPMAPCOUNT
    put(bytes, 20, 12);
    bytes.resize(220, 0xcd);
    const auto result = parse_dds(bytes);
    CHECK(result.ok && result.value.dxgi_format == 91);
    const auto& mips = result.value.mips;
    CHECK(mips.size() == 3);
    check_mip(mips[0], {3, 5, 148, 12, 5});
    check_mip(mips[1], {1, 2, 208, 4, 2});
    check_mip(mips[2], {1, 1, 216, 4, 1});
    check_truncation(bytes);
    CHECK(rejected(bytes, 20, 16));
    CHECK(rejected(bytes, 20, 0));
    CHECK(rejected(bytes, 132, 2)); // 1D
    CHECK(rejected(bytes, 132, 4)); // 3D
    CHECK(rejected(bytes, 136, 4)); // Texture cube
    CHECK(rejected(bytes, 140, 0));
    CHECK(rejected(bytes, 140, 2));

    const auto check_format = [](std::uint32_t format, std::size_t row, std::size_t rows) {
        auto texture = header(7, 6);
        dx10(texture, format);
        texture.resize(148 + row * rows);
        const auto parsed = parse_dds(texture);
        CHECK(parsed.ok && parsed.value.dxgi_format == format);
        check_mip(parsed.value.mips.at(0), {7, 6, 148, row, rows});
    };
    for (auto f : {28u, 29u, 87u, 91u}) check_format(f, 28, 6);
    for (auto f : {71u, 72u, 80u}) check_format(f, 16, 2);
    for (auto f : {74u, 75u, 77u, 78u, 83u, 98u, 99u}) check_format(f, 32, 2);

    // Supply ample data so rejection cannot be caused by truncation or pitch.
    auto unsupported = header(4, 4);
    dx10(unsupported, 99);
    unsupported.resize(256);
    for (unsigned format : {0u, 27u, 30u, 70u, 81u, 84u, 88u, 95u, 97u, 0xffffffffu})
        CHECK(rejected(unsupported, 128, format));
    fourcc(unsupported, "BC5S");
    CHECK(!parse_dds(unsupported).ok);
}

} // namespace

int main() {
    test_dxt1_mips();
    test_legacy_formats();
    test_dx10();
    std::cout << "DDS tests passed\n";
}
