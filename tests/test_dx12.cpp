#include "apmod/dx12_probe.hpp"
#include "dx12_view.hpp"

#include <chrono>
#include <cstring>
#include <future>
#include <thread>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

static apmod::ResidentAsset texture(const char* name, std::uint32_t width, std::uint32_t height,
                                    std::initializer_list<std::uint32_t> pixels,
                                    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM) {
    const auto bytes = static_cast<std::uint32_t>(pixels.size() * sizeof(std::uint32_t));
    const bool bc1 = format == DXGI_FORMAT_BC1_UNORM;
    const std::uint32_t words[] = {
        0x20534444, 124, bc1 ? 0x81007u : 0x100fu, height, width, bc1 ? bytes : width * 4, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        32, 4, 0x30315844, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0,
        format, D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, 1, 0
    };
    static_assert(sizeof(words) == 148);
    apmod::ResidentAsset asset;
    asset.path = name;
    asset.bytes.resize(sizeof(words) + bytes);
    std::memcpy(asset.bytes.data(), words, sizeof(words));
    std::memcpy(asset.bytes.data() + sizeof(words), pixels.begin(), bytes);
    auto image = apmod::parse_dds(asset.bytes);
    if (!image.ok) throw std::runtime_error(image.error);
    asset.dds = std::move(image.value);
    return asset;
}

static void test_budget() {
    using apmod::dx12::MemoryBudget;
    const MemoryBudget shared{true, 150, 0}, discrete{false, 100, 50};
    shared.require(100, 50, 150);
    discrete.require(100, 50, 150);
    auto reject = [](MemoryBudget budget, UINT64 local, UINT64 transfer, UINT64 cap, const char* expected) {
        try {
            budget.require(local, transfer, cap);
        } catch (const std::runtime_error& error) {
            if (std::string(error.what()).find(expected) != std::string::npos) return;
            throw;
        }
        throw std::runtime_error("accepted over-budget GPU allocation");
    };
    reject(shared, 100, 51, 200, "DXGI local");
    reject(discrete, 101, 49, 200, "DXGI local");
    reject(discrete, 99, 51, 200, "DXGI non-local");
    reject(discrete, 100, 50, 149, "combined peak");
    reject({true, 0, 0}, 1, 0, 100, "DXGI local");
    reject(shared, UINT64_MAX, 1, UINT64_MAX, "overflow");
}

static void finish_reload(apmod::Dx12View& view) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!view.poll_reload()) {
        if (!view.reload_busy() || std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("reload did not finish");
        std::this_thread::yield();
    }
}

static void test_reload(const apmod::ResidentSet& resources, const std::vector<apmod::CharacterModel>& models,
                        const apmod::CharacterMemory& memory) {
    const auto overlap = memory.resident_bytes() + memory.peak_bytes();
    const auto swapped = [&] { return apmod::CharacterBatch{resources, {models[1], models[0]}}; };
    apmod::Dx12View limited(nullptr, true, resources, models, overlap - 1);
    const auto before = limited.capture_switch();
    limited.start_reload(swapped);
    try {
        finish_reload(limited);
        throw std::runtime_error("reload ignored live resource allocations");
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find("GPU budget exceeded (combined peak)") == std::string::npos) throw;
    }
    if (limited.reload_busy() || limited.capture_switch() != before)
        throw std::runtime_error("over-budget reload changed the displayed resources");

    apmod::Dx12View view(nullptr, true, resources, models, overlap);
    std::promise<void> release;
    auto gate = release.get_future().share();
    view.start_reload([gate, swapped] {
        if (gate.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
            throw std::runtime_error("blocked waiting for the view");
        return swapped();
    });
    if (!view.reload_busy() || view.start_reload(swapped) || view.poll_reload() || view.capture_switch() != before)
        throw std::runtime_error("pending reload interrupted the old preview or accepted a second job");
    release.set_value();
    finish_reload(view);
    const auto after = view.capture_switch();
    if (after[0] != before[1] || after[1] != before[0] || after[2] != before[1])
        throw std::runtime_error("reload did not replace both meshes and textures together");
    if (view.poll_reload() || view.reload_busy()) throw std::runtime_error("completed draws retained the old resources");
    view.start_reload([&] { return apmod::CharacterBatch{resources, models}; });
    finish_reload(view);
    if (view.capture_switch() != before) throw std::runtime_error("second reload did not restore the original pair");
}

static void test_character_switch() {
    apmod::ResidentSet resources;
    // Only the last padded row of each texture has the expected sample.
    resources.assets = {texture("red.dds", 4, 12, {0x07e0, 0, 0x001f, 0, 0x8000, 0}, DXGI_FORMAT_BC1_UNORM),
                        texture("blue-green.dds", 2, 3, {0, 0, 0, 0, 0xffff0000, 0xff008000},
                                DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)};
    resources.mods = {{"triangle", {0}}, {"square", {1}}};
    std::string adapter;
    auto device = apmod::dx12::create_device(true, adapter);
    UINT64 end = 3 * (sizeof(apmod::MeshVertex) + sizeof(std::uint32_t));
    for (const auto& asset : resources.assets) {
        const auto start = end;
        const auto plan = apmod::dx12::plan_texture(device.Get(), asset, end);
        const auto pitch = plan.layout.Footprint.RowPitch;
        if (plan.layout.Offset < start || plan.layout.Offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT ||
            pitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT || plan.rows != 3 || plan.row_bytes != 8 ||
            end < plan.layout.Offset + 2 * pitch + plan.row_bytes)
            throw std::runtime_error("misaligned or overlapping DDS upload footprints");
    }
    const auto vertex = [](float x, float y) {
        return apmod::MeshVertex{{x, y, 0}, {0, 0, 1}, {0.75f, 0.8f}};
    };
    std::vector<apmod::CharacterModel> models(2);
    models[0] = {{vertex(-0.8f, -0.8f), vertex(0, 0.8f), vertex(0.8f, -0.8f)}, {0, 1, 2}, 0};
    models[1] = {{vertex(-0.8f, -0.8f), vertex(-0.8f, 0.8f), vertex(0.8f, 0.8f), vertex(0.8f, -0.8f)},
                 {0, 1, 2, 0, 2, 3}, 1};
    apmod::Dx12View view(nullptr, true, resources, models);
    const auto& fixed = view.memory();
    if (fixed.palette_bytes || fixed.staging_bytes != D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT ||
        fixed.default_bytes != 6 * fixed.staging_bytes)
        throw std::runtime_error("unexpected WARP allocation sizes for two static meshes and one upload buffer");
    try {
        apmod::Dx12View over(nullptr, true, resources, models, fixed.peak_bytes() - 1);
        throw std::runtime_error("character upload exceeded budget by one byte");
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find("GPU budget exceeded (combined peak)") == std::string::npos) throw;
    }
    test_reload(resources, models, fixed);
    apmod::Dx12View exact(nullptr, true, resources, models, fixed.peak_bytes());
    models[0].bones = {{-1, {0, 0, 0}, 1.57079633f}};
    models[0].skin.assign(3, {{0, 0, 0, 0}, {255, 0, 0, 0}});
    apmod::Dx12View mixed(nullptr, true, resources, models);
    if (view.rigged(0) || !mixed.rigged(0) || mixed.rigged(1))
        throw std::runtime_error("unexpected rigged state on static/mixed view");

    auto team_models = models;
    team_models.resize(4);
    team_models[2] = models[0];
    team_models[3] = models[1];
    apmod::Dx12View team(nullptr, true, resources, team_models);
    const auto team_frames = team.capture_switch({}, {0, 1, 2});
    if (team.memory().default_bytes <= fixed.default_bytes || team_frames[0] == team_frames[1] ||
        team_frames[2] != team_frames[0])
        throw std::runtime_error("four-slot preview did not preserve independent slot resources");

    apmod::CharacterModel multi;
    multi.parts = {
        {models[0].vertices, models[0].indices, 0, models[0].bones, models[0].skin},
        {models[1].vertices, models[1].indices, 1, models[1].bones, models[1].skin}
    };
    apmod::Dx12View multipart(nullptr, true, resources, {multi});
    const auto multipart_frames = multipart.capture_switch({}, {0, 0, 0});
    const auto single_part_frame = mixed.capture_switch({}, {0, 0, 0});
    if (multipart.part_count(0) != 2 || multipart_frames[0] != multipart_frames[2] ||
        multipart_frames[0] == single_part_frame[0])
        throw std::runtime_error("multi-part character did not draw every submesh");
    resources.assets[1].bytes.pop_back();
    try {
        apmod::Dx12View truncated(nullptr, true, resources, models, 0);
        throw std::runtime_error("accepted truncated second DDS");
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find("invalid DDS mip 0 layout") == std::string::npos) throw;
    }
    models.resize(1);
    resources.mods.resize(1);
    resources.assets.resize(1);
    apmod::Dx12View single(nullptr, true, resources, models);
    if (mixed.memory().default_bytes != fixed.default_bytes + 2 * fixed.staging_bytes ||
        mixed.memory().staging_bytes != fixed.staging_bytes || mixed.memory().palette_bytes != fixed.staging_bytes ||
        mixed.memory().resident_bytes() != single.memory().resident_bytes() + 3 * fixed.staging_bytes)
        throw std::runtime_error("GPU budget missed skinned vertices, weights, palettes or a model slot");

    resources = {};
    models = {};
    const auto frames = view.capture_switch();
    if (exact.capture_switch() != frames) throw std::runtime_error("exact peak budget changed output");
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
    if (poses[0] == poses[2])
        throw std::runtime_error("opposite skin poses produced identical images; dispatches=" +
                                 std::to_string(mixed.skin_stats().dispatches) +
                                 " first_equals_static=" + std::to_string(poses[0] == frames[0]) +
                                 " first_equals_second=" + std::to_string(poses[0] == poses[1]));
    if (poses[0] == frames[0]) throw std::runtime_error("nonzero skin pose did not deform the triangle");
    if (poses[1] != frames[1]) throw std::runtime_error("static slot changed while another slot was skinned");
    if (mixed.skin_stats().dispatches != 2)
        throw std::runtime_error("expected two skin dispatches, got " + std::to_string(mixed.skin_stats().dispatches));
    const auto solo = single.capture_switch({0, 1, 0}, {0, 0, 0});
    if (solo[0] != frames[0] || solo[1] != poses[0] || solo[2] != frames[0] || single.skin_stats().dispatches != 1)
        throw std::runtime_error("single-character preview differs from the same model in a pair");
    const auto reused = mixed.capture_switch({-1, 1, -1});
    if (reused[0] != poses[2] || reused[2] != poses[2] || mixed.skin_stats().reused != 2 ||
        mixed.skin_stats().dispatches != 2 || mixed.capture_switch() != frames)
        throw std::runtime_error("cached skin or bind pose was lost");
    const auto tilted = mixed.capture_switch({}, {0, 1, 0}, 0.45f, 1.35f);
    if (tilted[0] == frames[0] || tilted[1] == frames[1] || tilted[2] != tilted[0])
        throw std::runtime_error("camera pitch or zoom did not affect the rendered frame");
    if (mixed.capture_switch() != frames) throw std::runtime_error("camera reset changed the baseline image");
    std::cout << "WARP indexed mesh, DDS and skinned pose switch passed\n";
}

int main() try {
    test_budget();
    constexpr std::uint32_t a = 0x80402010, b = 0xff1234cd;
    apmod::ResidentSet set;
    set.assets = {{}, texture("a.dds", 1, 1, {a}), texture("b.dds", 1, 1, {b})};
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
