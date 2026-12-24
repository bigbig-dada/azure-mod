#include "apmod/dx12_probe.hpp"
#include "dx12_view.hpp"

#include <array>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

static apmod::ResidentAsset texture(const char* name, std::initializer_list<std::uint32_t> pixels,
                                    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM) {
    const auto width = static_cast<std::uint32_t>(pixels.size());
    const std::uint32_t words[] = {
        0x20534444, 124, 0x100f, 1, width, width * 4, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        32, 4, 0x30315844, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0,
        format, D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, 1, 0
    };
    static_assert(sizeof(words) == 148);
    apmod::ResidentAsset asset;
    asset.path = name;
    asset.bytes.resize(sizeof(words) + width * 4);
    std::memcpy(asset.bytes.data(), words, sizeof(words));
    std::memcpy(asset.bytes.data() + sizeof(words), pixels.begin(), width * 4);
    auto image = apmod::parse_dds(asset.bytes);
    if (!image.ok) throw std::runtime_error(image.error);
    asset.dds = std::move(image.value);
    return asset;
}

static void test_character_switch() {
    apmod::ResidentSet resources;
    resources.assets = {texture("red.dds", {0xff000080}),
                        texture("blue-green.dds", {0xffff0000, 0xff008000}, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)};
    resources.mods = {{"triangle", {0}}, {"square", {1}}};
    const auto vertex = [](float x, float y) {
        return apmod::MeshVertex{{x, y, 0}, {0, 0, 1}, {0.75f, 0.5f}};
    };
    std::array<apmod::CharacterModel, 2> models;
    models[0] = {{vertex(-0.8f, -0.8f), vertex(0, 0.8f), vertex(0.8f, -0.8f)}, {0, 1, 2}, 0};
    models[1] = {{vertex(-0.8f, -0.8f), vertex(-0.8f, 0.8f), vertex(0.8f, 0.8f), vertex(0.8f, -0.8f)},
                 {0, 1, 2, 0, 2, 3}, 1};
    apmod::Dx12View view(nullptr, true, resources, models);
    models[0].bones = {{-1, {0, 0, 0}, 1.57079633f}};
    models[0].skin.assign(3, {{0, 0, 0, 0}, {255, 0, 0, 0}});
    apmod::Dx12View mixed(nullptr, true, resources, models);
    resources = {};
    models = {};
    const auto frames = view.capture_switch();
    constexpr auto width = apmod::Dx12View::size;
    constexpr auto center = (width / 2) * width + width / 2;
    constexpr auto shoulder = (width / 4) * width + width / 4;
    const auto red = frames[0][center];
    const auto green = frames[1][center];
    const auto midtone = [](unsigned value) { return value >= 115 && value <= 135; };
    if (!midtone(red & 255) || !midtone((green >> 8) & 255) || (red & 0xffff00) || (green & 0xff00ff))
        throw std::runtime_error("wrong texture, UV or sRGB conversion");
    if (frames[0][shoulder] != frames[0][0] || frames[1][shoulder] == frames[1][0])
        throw std::runtime_error("mesh did not switch from triangle to square");
    if (frames[0] != frames[2]) throw std::runtime_error("switch back did not restore the first image");
    if (view.skin_stats().dispatches || mixed.capture_switch() != frames || mixed.skin_stats().dispatches)
        throw std::runtime_error("static or bind pose incorrectly dispatched skinning");
    const auto poses = mixed.capture_switch({1, 1, -1});
    if (poses[0] == poses[2] || poses[0] == frames[0] || poses[1] != frames[1] ||
        mixed.skin_stats().dispatches != 2)
        throw std::runtime_error("palette pages aliased or static slot changed");
    const auto reused = mixed.capture_switch({-1, 1, -1});
    if (reused[0] != poses[2] || reused[2] != poses[2] || mixed.skin_stats().reused != 2 ||
        mixed.skin_stats().dispatches != 2 || mixed.capture_switch() != frames)
        throw std::runtime_error("cached skin or bind pose was lost");
    std::cout << "WARP indexed mesh, DDS and skinned pose switch passed\n";
}

int main() try {
    constexpr std::uint32_t a = 0x80402010, b = 0xff1234cd;
    apmod::ResidentSet set;
    set.assets = {{}, texture("a.dds", {a}), texture("b.dds", {b})};
    set.mods = {{"A", {0, 1, 2}}, {"B", {2}}};
    set.total_bytes = set.assets[1].bytes.size() + set.assets[2].bytes.size();

    auto result = apmod::probe_dx12(set, 7, true);
    if (!result.ok) {
        std::cerr << "WARP probe failed: " << result.error << '\n';
        return 1;
    }
    const auto& report = result.value;
    if (report.first_rgba != a || report.second_rgba != b) {
        std::cerr << "Unexpected RGBA samples: " << std::hex << report.first_rgba << ' '
                  << report.second_rgba << '\n';
        return 1;
    }
    set.mods[1].assets = {0};
    auto missing = apmod::probe_dx12(set, 2, true);
    if (missing.ok || missing.error.find("DDS") == std::string::npos) {
        std::cerr << "Expected a missing DDS error, got: " << missing.error << '\n';
        return 1;
    }
    std::cout << report.adapter << ": WARP smoke test passed (" << report.gpu_ms << " ms)\n";
    test_character_switch();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
