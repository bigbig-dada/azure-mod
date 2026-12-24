#include "bench.hpp"

#include "apmod/resident.hpp"
#ifdef _WIN32
#include "apmod/dx12_probe.hpp"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

bool parse_number(std::string_view text, std::uint32_t low, std::uint32_t high, std::uint32_t& value) {
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && value >= low && value <= high;
}

void report_cpu(const apmod::ResidentSet& set, std::uint32_t iterations) {
    // One selection can take less than a single Windows timer tick.
    constexpr std::uint32_t batch = 64;
    std::vector<double> samples;
    samples.reserve((iterations + batch - 1) / batch);
    std::uint64_t checksum = 0;
    for (std::uint32_t first = 0; first < iterations; first += batch) {
        const auto end = std::min(first + batch, iterations);
        const auto start = Clock::now();
        for (auto i = first; i < end; ++i) {
            const auto* mod = set.select(i % 2);
            for (auto index : mod->assets) {
                const auto& bytes = set.assets[index].bytes;
                const volatile std::uint8_t* data = bytes.data();
                checksum += data[0] + data[bytes.size() - 1];
            }
        }
        const std::chrono::duration<double, std::nano> ns = Clock::now() - start;
        samples.push_back(ns.count() / (end - first));
    }

    std::sort(samples.begin(), samples.end());
    const auto percentile = [&](std::size_t p) { return samples[(p * samples.size() - 1) / 100]; };
    std::cout << "CPU selection+touch: iterations=" << iterations << " batch_max=" << batch
              << " p50_ns=" << percentile(50) << " p99_ns=" << percentile(99)
              << " max_ns=" << samples.back() << " checksum=" << checksum << "\n";
}

void report_draws(const apmod::ResidentSet& set, const std::vector<apmod::DrawKey>& draws,
                  std::uint32_t iterations) {
    apmod::DrawMatcher matcher;
    matcher.reset(set.draw_rules);
    for (const auto key : draws) matcher.match(key);
    const auto warm = matcher.stats();
    std::array<std::uint32_t, 3> selected{};
    std::size_t cursor = 0;
    const auto start = Clock::now();
    for (std::uint32_t i = 0; i < iterations; ++i) {
        const auto slot = matcher.match(draws[cursor]);
        ++selected[slot.value_or(2)];
        if (++cursor == draws.size()) cursor = 0;
    }
    const std::chrono::duration<double, std::nano> ns = Clock::now() - start;
    const auto& stats = matcher.stats();
    std::cout << "CPU draw match: rules=" << set.draw_rules.size() << " skipped=" << set.skipped_overrides
              << " warmup=" << draws.size() << " iterations=" << iterations << " mean_ns=" << ns.count() / iterations
              << " hits=" << stats.hits - warm.hits << " negative_hits=" << stats.negative_hits - warm.negative_hits
              << " misses=" << stats.misses - warm.misses << " candidates=" << stats.candidates - warm.candidates
              << " selected_a=" << selected[0] << " selected_b=" << selected[1] << " unmatched=" << selected[2] << '\n';
}

} // namespace

int run_bench(int argc, char* argv[]) try {
    if (argc < 5 || !argv[1][0]) return 2;
    for (int i = 3; i <= 4; i++) {
        if (!argv[i][0] || std::string_view(argv[i]).find("--") == 0) return 2;
    }

    std::uint32_t iterations = 0, budget_mib = 0;
    bool dx12 = false, warp = false;
    std::vector<apmod::DrawKey> draws;
    for (int i = 5; i < argc; i++) {
        const std::string_view flag = argv[i];
        if (flag == "--draw" && i + 3 < argc) {
            const auto key = apmod::parse_draw_key(argv[i + 1], argv[i + 2], argv[i + 3]);
            if (!key) return 2;
            draws.push_back(*key);
            i += 3;
        } else if (flag == "--iterations" && iterations == 0) {
            if (++i >= argc || !parse_number(argv[i], 2, 100000, iterations)) return 2;
        } else if (flag == "--budget-mib" && budget_mib == 0) {
            if (++i >= argc || !parse_number(argv[i], 1, 16384, budget_mib)) return 2;
        } else if (flag == "--dx12" && !dx12) {
            dx12 = true;
        } else if (flag == "--warp" && !warp) {
            warp = true;
        } else {
            return 2;
        }
    }
    if (warp && !dx12) return 2;
#ifndef _WIN32
    if (dx12) {
        std::cerr << "Error: --dx12 is unsupported on this platform; it requires Windows.\n";
        return 1;
    }
#endif
    if (iterations == 0) iterations = 10000;
    if (budget_mib == 0) budget_mib = 512;

    const auto mods_dir = std::filesystem::u8path(argv[1]);
    const std::vector<std::string> names{argv[3], argv[4]};
    const std::uint64_t budget_bytes = budget_mib * 1024ULL * 1024;
    const auto start = Clock::now();
    const auto loaded = apmod::preload_mods(mods_dir, names, budget_bytes);
    const std::chrono::duration<double, std::milli> elapsed = Clock::now() - start;
    if (!loaded.ok) {
        std::cerr << "Error: " << loaded.error << "\n";
        return 1;
    }
    const auto& set = loaded.value;
    if (!set.select(0) || !set.select(1)) {
        std::cerr << "Error: benchmark requires two prepared mods.\n";
        return 1;
    }
    std::cout << "Preload: unique_assets=" << set.assets.size() << " unique_bytes=" << set.total_bytes
              << " budget_mib=" << budget_mib << " preload_ms=" << elapsed.count() << "\n";
    report_cpu(set, iterations);
    if (!draws.empty()) report_draws(set, draws, iterations);

#ifdef _WIN32
    if (dx12) {
        const auto probe = apmod::probe_dx12(set, iterations, warp);
        if (!probe.ok) {
            std::cerr << "Error: DX12 probe: " << probe.error << "\n";
            return 1;
        }
        const auto& report = probe.value;
        std::cout << "DX12 standalone GPU probe (one texture per mod, whole compute run): adapter="
                  << report.adapter << " gpu_ms=" << report.gpu_ms << std::hex << std::setfill('0')
                  << " first_rgba=0x" << std::setw(8) << report.first_rgba
                  << " second_rgba=0x" << std::setw(8) << report.second_rgba
                  << std::dec << std::setfill(' ') << "\n";
    }
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Error: benchmark failed: " << e.what() << "\n";
    return 1;
}
