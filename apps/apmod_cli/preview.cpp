#include "preview.hpp"
#include "preview_window.hpp"

#include <charconv>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

namespace {

using apmod::Dx12View;

void write_bitmap(const fs::path& path, std::vector<std::uint32_t>& frame) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    info.biSize = sizeof(info);
    info.biWidth = Dx12View::size;
    info.biHeight = -static_cast<LONG>(Dx12View::size);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = Dx12View::size * Dx12View::size * 4;
    file.bfSize = file.bfOffBits + info.biSizeImage;
    for (auto& color : frame) {
        color = (color & 0xff00ff00u) | ((color & 0xff) << 16) | ((color >> 16) & 0xff);
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(frame.data()), info.biSizeImage);
    out.close();
    if (!out) throw std::runtime_error("cannot write " + path.u8string());
}

} // namespace

int run_preview(int argc, char* argv[]) try {
    if (argc < 5 || !argv[1][0]) return 2;
    int name_end = 3;
    while (name_end < argc && argv[name_end][0] && std::string_view(argv[name_end]).find("--") != 0) ++name_end;
    const auto count = static_cast<std::size_t>(name_end - 3);
    if (count < 2 || count > 4) return 2;
    for (int i = 3; i < name_end; ++i) {
        if (!argv[i][0] || std::string_view(argv[i]).find("--") == 0) return 2;
    }
    bool warp = false, benchmark = false, playing = true;
    float pose = 0;
    std::uint32_t gpu_budget_mib = 0;
    std::vector<apmod::DrawKey> draws;
    fs::path output;
    for (int i = name_end; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--warp" && !warp) warp = true;
        else if (arg == "--bench-skin" && !benchmark) benchmark = true;
        else if (arg == "--gpu-budget-mib" && !gpu_budget_mib && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, gpu_budget_mib);
            if (result.ec != std::errc{} || result.ptr != end || !gpu_budget_mib || gpu_budget_mib > 16384) return 2;
        } else if (arg == "--draw" && i + 3 < argc) {
            const auto key = apmod::parse_draw_key(argv[i + 1], argv[i + 2], argv[i + 3]);
            if (!key) return 2;
            draws.push_back(*key);
            i += 3;
        } else if (arg == "--pose" && playing && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, pose);
            if (result.ec != std::errc{} || result.ptr != end || !(pose >= -1 && pose <= 1)) return 2;
            playing = false;
        } else if (arg == "--capture" && output.empty() && i + 1 < argc) {
            const std::string_view dir = argv[++i];
            if (dir.empty() || dir.find("--") == 0) return 2;
            output = fs::u8path(dir);
        } else return 2;
    }
    if (benchmark && (!output.empty() || !playing)) return 2;
    if (!draws.empty() && (draws.size() != 2 || output.empty())) return 2;

    std::vector<std::string> names;
    for (int i = 3; i < name_end; ++i) names.emplace_back(argv[i]);
    auto loaded = apmod::preload_mods(fs::u8path(argv[1]), names, apmod::preview_budget);
    if (!loaded.ok) throw std::runtime_error(loaded.error);
    std::array<std::size_t, 3> slots{0, 1, 0};
    if (!draws.empty()) {
        apmod::DrawMatcher matcher;
        matcher.reset(std::move(loaded.value.draw_rules));
        for (auto& slot : slots) {
            const auto matched = matcher.match(draws[slot]);
            if (!matched) throw std::runtime_error("no static draw match for --draw " + std::to_string(slot + 1));
            slot = *matched;
        }
        std::cout << "Draw slots (zero-based): " << slots[0] << ' ' << slots[1] << ' ' << slots[2]
                  << " hits=" << matcher.stats().hits << " misses=" << matcher.stats().misses << '\n';
    }
    std::vector<apmod::CharacterModel> models(names.size());
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& name = loaded.value.mods[i].name;
        auto model = apmod::prepare_character_parts(loaded.value, i);
        if (!model.ok) throw std::runtime_error(name + ": " + model.error);
        models[i] = std::move(model.value);
        const auto& texture = loaded.value.assets[models[i].parts.empty() ? models[i].texture : models[i].parts.front().texture];
        std::cout << "[" << i + 1 << "] " << name << "  vertices=" << models[i].vertex_count()
                  << " triangles=" << models[i].index_count() / 3 << " parts="
                  << (models[i].parts.empty() ? 1 : models[i].parts.size()) << " texture=" << texture.dds->width
                  << 'x' << texture.dds->height << " rigged=" << models[i].rigged() << '\n';
        if (benchmark && !models[i].rigged()) throw std::runtime_error("--bench-skin requires rigged models");
    }
    std::optional<apmod::PreviewWindow> window;
    if (output.empty() && !benchmark) {
        SetProcessDPIAware();
        window.emplace(fs::u8path(argv[1]), loaded.value, models, warp);
    }
    const auto gpu_budget = gpu_budget_mib ? gpu_budget_mib * 1024ULL * 1024 : UINT64_MAX;
    Dx12View view(window ? window->handle() : nullptr, warp, loaded.value, models, gpu_budget);
    models.clear();
    loaded.value = {};
    const auto& memory = view.memory();
    std::cout << "DX12: " << view.adapter() << '\n'
              << "GPU character memory (bytes): resident=" << memory.resident_bytes()
              << " staging=" << memory.staging_bytes << " peak=" << memory.peak_bytes()
              << " uma=" << memory.budget.uma << " local_available=" << memory.budget.local_available;
    if (!memory.budget.uma) std::cout << " nonlocal_available=" << memory.budget.nonlocal_available;
    std::cout << std::endl;
    if (benchmark) {
        const auto ms = view.benchmark_skin_ms();
        std::cout << "GPU skin: warmup=" << Dx12View::skin_warmup << " dispatches="
                  << view.skin_stats().dispatches << " gpu_ms=" << ms
                  << " mean_us=" << ms * 1000 / Dx12View::skin_iterations << '\n';
        return 0;
    }
    if (window) {
        window->interact(view, pose, playing);
    } else {
        auto frames = view.capture_switch({pose, pose, pose}, slots);
        if (frames[0] != frames[2]) {
            std::size_t different = 0, first = 0;
            for (std::size_t i = 0; i < frames[0].size(); ++i) {
                if (frames[0][i] != frames[2][i]) {
                    if (!different) first = i;
                    ++different;
                }
            }
            throw std::runtime_error("A/B/A switch did not restore the first frame: different_pixels=" +
                                     std::to_string(different) + " first_index=" + std::to_string(first) +
                                     " a_equals_b=" + std::to_string(frames[0] == frames[1]) +
                                     " b_equals_return=" + std::to_string(frames[1] == frames[2]));
        }
        if (!fs::create_directory(output)) throw std::runtime_error("output directory already exists");
        write_bitmap(output / "01-A.bmp", frames[0]);
        write_bitmap(output / "02-B.bmp", frames[1]);
        write_bitmap(output / "03-A.bmp", frames[2]);
        std::cout << "A/B/A capture: " << output.u8string() << " (first frame restored)\n";
    }
    std::cout << "GPU skin: dispatches=" << view.skin_stats().dispatches
              << " reused=" << view.skin_stats().reused << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Error: preview: " << e.what() << '\n';
    return 1;
}
