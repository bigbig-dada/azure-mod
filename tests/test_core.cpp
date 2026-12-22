#include "apmod/conflict_checker.hpp"
#include "apmod/ini_parser.hpp"
#include "apmod/mod_store.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] " #cond << "\n";  \
            g_failures++;                                                                \
        }                                                                                \
    } while (0)

struct TempDir {
    fs::path path;
    TempDir() {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("apmod_test_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

static void write_text(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

static void test_ini_parser() {
    std::string ini =
        "\xEF\xBB\xBF; header comment\r\n"
        "[Constants]\r\n"
        "hash = ignored0\r\n"
        "[TextureOverrideCharIB]\r\n"
        "Hash = 1A2B3C4D ; inline\r\n"
        "match_first_index = 0\r\n"
        "\r\n"
        "[TextureOverrideNoHash]\r\n"
        "ib = ResourceFoo\r\n"
        "[ShaderOverrideFX]\r\n"
        "hash = DEADBEEF\r\n";

    std::istringstream ss(ini);
    auto entries = apmod::parse_ini_stream(ss, "ModA", "sub/mod.ini");

    CHECK(entries.size() == 2);
    if (entries.size() == 2) {
        CHECK(entries[0].mod_name == "ModA");
        CHECK(entries[0].rel_ini == "sub/mod.ini");
        CHECK(entries[0].section == "TextureOverrideCharIB");
        CHECK(entries[0].hash == "1a2b3c4d");
        CHECK(entries[0].first_index == "0");

        CHECK(entries[1].section == "ShaderOverrideFX");
        CHECK(entries[1].hash == "deadbeef");
        CHECK(entries[1].first_index.empty());
    }
}

static void test_conflict_rules() {
    std::vector<apmod::OverrideEntry> entries = {
        {"ModA", "a.ini", "TextureOverrideA0", "1a2b3c4d", "0"},
        {"ModA", "a.ini", "TextureOverrideA1", "1a2b3c4d", "0"},    // same mod -> ignored
        {"ModB", "b.ini", "TextureOverrideB1", "1a2b3c4d", "1200"}, // different index -> ok
        {"ModC", "c.ini", "TextureOverrideC0", "1a2b3c4d", "0"},    // same index -> clash with ModA (x2)
        {"ModD", "d.ini", "TextureOverrideAll", "deadbeef", ""},    // wildcard -> clashes with ModE
        {"ModE", "e.ini", "TextureOverrideSub", "deadbeef", "600"},
    };

    auto conflicts = apmod::find_conflicts(entries);
    CHECK(conflicts.size() == 3);
    if (conflicts.size() == 3) {
        CHECK(conflicts[0].hash == "1a2b3c4d");
        CHECK(conflicts[0].a.mod_name == "ModA");
        CHECK(conflicts[0].b.mod_name == "ModC");
        CHECK(conflicts[2].hash == "deadbeef");
        CHECK(conflicts[2].a.mod_name == "ModD");
        CHECK(conflicts[2].b.mod_name == "ModE");
    }
}

static void test_mod_store_and_dir_check() {
    TempDir tmp;
    fs::create_directories(tmp.path / ".hidden");
    write_text(tmp.path / "ModA" / "a.ini",
               "[TextureOverrideHead]\nhash = aaaa1111\nmatch_first_index = 0\n");
    write_text(tmp.path / "ModA" / "DISABLED_Alt" / "alt.ini",
               "[TextureOverrideAlt]\nhash = bbbb2222\n");
    write_text(tmp.path / "ModA" / "DISABLED_extra.ini",
               "[TextureOverrideExtra]\nhash = bbbb2222\n");
    write_text(tmp.path / "ModB" / "b.ini",
               "[TextureOverrideBody]\nhash = aaaa1111\nmatch_first_index = 2400\n"
               "[TextureOverrideFX]\nhash = bbbb2222\n");
    write_text(tmp.path / "DISABLED_ModC" / "c.ini",
               "[TextureOverrideHead]\nhash = aaaa1111\nmatch_first_index = 0\n");

    CHECK(!apmod::is_safe_name(""));
    CHECK(!apmod::is_safe_name(".."));
    CHECK(!apmod::is_safe_name("../evil"));
    CHECK(!apmod::is_safe_name("a\\b"));
    CHECK(apmod::is_safe_name("ModA"));

    auto list_res = apmod::list_mods(tmp.path);
    CHECK(list_res.ok);
    CHECK(list_res.value.size() == 3); // .hidden ignored

    auto check1 = apmod::check_mods_dir(tmp.path);
    CHECK(check1.ok);
    CHECK(check1.value.enabled_mods == 2);
    CHECK(check1.value.ini_files == 2);
    CHECK(check1.value.conflicts.empty());

    // Enable ModC -> triggers conflict with ModA
    CHECK(apmod::set_mod_enabled(tmp.path, "ModC", true).ok);
    auto check2 = apmod::check_mods_dir(tmp.path);
    CHECK(check2.ok);
    CHECK(check2.value.enabled_mods == 3);
    CHECK(check2.value.conflicts.size() == 1);

    // Disable ModC -> clean again
    CHECK(apmod::set_mod_enabled(tmp.path, "ModC", false).ok);
    CHECK(apmod::check_mods_dir(tmp.path).value.conflicts.empty());

    // Guard against overwrite collision
    fs::create_directories(tmp.path / "ModC");
    CHECK(!apmod::set_mod_enabled(tmp.path, "ModC", false).ok);
    CHECK(!apmod::set_mod_enabled(tmp.path, "DISABLED_ModC", true).ok);
    CHECK(!apmod::set_mod_enabled(tmp.path, "../outside", true).ok);
}

int main() {
    test_ini_parser();
    test_conflict_rules();
    test_mod_store_and_dir_check();

    if (g_failures > 0) {
        std::cerr << g_failures << " unit test check(s) failed.\n";
        return 1;
    }
    std::cout << "All core unit tests passed.\n";
    return 0;
}
