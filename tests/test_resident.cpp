#include "apmod/mod_index.hpp"
#include "apmod/resident.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using apmod::preload_mods;

namespace {

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] " #cond "\n"; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

void write_file(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    CHECK(out << bytes);
}

std::string resource(const std::string& filename) {
    return "[ResourceBody]\nfilename = " + filename + "\n";
}

void expect_error(const apmod::Result<apmod::ResidentSet>& result, const std::string& error) {
    CHECK(!result.ok);
    if (result.error.find(error) == std::string::npos) {
        std::cerr << "Expected '" << error << "', got '" << result.error << "'\n";
        std::exit(EXIT_FAILURE);
    }
    CHECK(result.value.assets.empty() && result.value.mods.empty() && !result.value.total_bytes);
}

void test_residency(const fs::path& mods) {
    const auto a = mods / "A";
    const auto b = mods / "DISABLED_B";
    const auto missing = resource("missing.buf");
    write_file(a / "sub/main.INI", resource("..\\mesh.buf") + "[ResourceTex]\nfilename=..\\tex.DDS\n");
    write_file(a / "a.ini", resource("./mesh.buf") + resource("mesh.buf"));
    write_file(a / "disabled_bad.ini", missing);
    write_file(a / "DISABLED_old/bad.ini", missing);
    write_file(a / ".backup/bad.ini", missing);
    write_file(mods / "Other/bad.ini", missing);
    write_file(a / "mesh.buf", std::string("x\0y", 3));
    std::string dds(136, '\0');
    dds.replace(0, 4, "DDS ");
    dds[4] = 124;
    dds[8] = 7;
    dds[9] = 16;
    dds[12] = dds[16] = 4;
    dds[76] = 32;
    dds[80] = 4;
    dds.replace(84, 4, "DXT1");
    dds[109] = 16;
    write_file(a / "tex.DDS", dds);
    write_file(b / "b.ini", resource("mesh.buf"));
    write_file(b / "mesh.buf", "b");

    expect_error(preload_mods(mods, {"A", "B"}, 139), "budget");
    expect_error(preload_mods(mods, {"A"}, 0), "budget");
    expect_error(preload_mods(mods, {"B", "DISABLED_B"}, 10), "duplicate");
    expect_error(preload_mods(mods, {"B", "Other"}, 10), "missing.buf");
    expect_error(preload_mods(mods, {"missing"}, 10), "not found");
    expect_error(preload_mods(mods, {"../A"}, 10), "invalid mod name");
    expect_error(preload_mods(mods, {}, 10), "no mods");
    expect_error(preload_mods(mods / "missing", {"A"}, 10), "not a directory");

    const auto loaded = preload_mods(mods, {"B", "A"}, 140);
    if (!loaded.ok) std::cerr << loaded.error << '\n';
    CHECK(loaded.ok);
    CHECK(fs::exists(b / "mesh.buf") && !fs::exists(mods / "B"));
    write_file(mods / "disabledB/c.ini", resource("bad"));
    expect_error(preload_mods(mods, {"B"}, 10), "ambiguous");
    CHECK(preload_mods(mods, {"DISABLED_B"}, 1).ok);
    fs::remove_all(mods);

    const auto& set = loaded.value;
    CHECK(set.assets.size() == 3 && set.total_bytes == 140);
    CHECK(set.select(2) == nullptr && set.select(0) && set.select(1));
    CHECK(set.select(0)->name == "DISABLED_B" && set.select(1)->name == "A");
    CHECK(set.select(0)->assets == std::vector<std::size_t>{0});
    CHECK(set.select(1)->assets == std::vector<std::size_t>({1, 2}));
    CHECK(!set.assets[1].dds && set.assets[1].bytes[1] == 0 && set.assets[1].bytes.back() == 'y');
    CHECK(set.assets[2].dds && set.assets[2].dds->dxgi_format == 71);
    CHECK(set.assets[2].dds->mips.at(0).offset == 128);
    for (std::size_t i = 0; i < 10000; ++i) {
        const auto& asset = set.assets[set.select(i % 2)->assets.front()];
        CHECK(asset.bytes.front() == (i % 2 ? 'x' : 'b'));
    }
}

void test_unicode(const fs::path& mods) {
    const auto root = mods / fs::u8path(u8"DISABLED_角色");
    const auto mesh = root / fs::u8path(u8"模型.buf");
    write_file(mesh, "xy");
    auto ini = resource(u8"模型.buf");
    if (fs::exists(root / fs::u8path(u8"模型.BUF"))) ini += resource(u8"模型.BUF");
    write_file(root / fs::u8path(u8"配置.ini"), ini);
    const auto loaded = preload_mods(mods, {u8"角色"}, 2);
    CHECK(loaded.ok && loaded.value.assets.size() == 1 && loaded.value.total_bytes == 2);
    const auto index = apmod::index_mods_dir(mods);
    CHECK(index.ok && index.value.stats.ini_files == 1 && index.value.stats.error_count == 0);
    CHECK(index.value.mods.at(0).inis.at(0).rel_ini == u8"配置.ini");
}

void test_invalid_resources(const fs::path& mods) {
    const auto root = mods / "A";
    const auto ini = root / "a.ini";
    const auto load = [&] { return preload_mods(mods, {"A"}, 1024); };
    write_file(ini, "[Constants]\n");
    expect_error(load(), "no file resources");
    write_file(root / "empty.buf", "");
    write_file(ini, resource("empty.buf"));
    expect_error(load(), "empty");
    write_file(root / "bad.dds", "DDS ");
    write_file(ini, resource("bad.dds"));
    expect_error(load(), "Truncated DDS");
    fs::create_directory(root / "dir");
    write_file(ini, resource("dir"));
    expect_error(load(), "missing");
    const auto outside = mods / "outside.buf";
    write_file(outside, "outside");
    write_file(ini, resource(""));
    expect_error(load(), "missing");
    for (const auto& path : {"../outside.buf", "dir/../../outside.buf", "/absolute.buf",
                             "C:\\foo.buf", "C:foo.buf", "\\\\server\\file", "file:stream"}) {
        write_file(ini, resource(path));
        expect_error(load(), "unsafe");
    }
    write_file(ini, resource(std::string("a\0b", 3)));
    expect_error(load(), "unsafe");
#ifndef _WIN32
    fs::create_symlink(outside, root / "link.buf");
    write_file(ini, resource("link.buf"));
    expect_error(load(), "unsafe");
    const auto index = apmod::index_mods_dir(mods);
    CHECK(index.ok && index.value.stats.error_count == 1);
    CHECK(index.value.mods.at(0).diagnostics.at(0).code == apmod::DiagnosticCode::UnsafeResourcePath);
    fs::create_symlink(outside, root / "link.ini");
    expect_error(load(), "INI outside");
    fs::create_directory_symlink(mods.parent_path(), mods / "Alias");
    expect_error(preload_mods(mods, {"Alias"}, 100), "invalid mod directory");
#endif
}

} // namespace

int main() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto tmp = fs::temp_directory_path() / ("apmod_resident_" + std::to_string(stamp));
    CHECK(fs::create_directory(tmp));
    test_residency(tmp / "Mods");
    test_unicode(tmp / fs::u8path(u8"模组"));
    test_invalid_resources(tmp / "Invalid");
    fs::remove_all(tmp);
    std::cout << "Resident tests passed\n";
}
