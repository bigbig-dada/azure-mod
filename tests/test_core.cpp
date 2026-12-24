#include "apmod/conflict_checker.hpp"
#include "apmod/hash_catalog.hpp"
#include "apmod/ini_parser.hpp"
#include "apmod/integrity.hpp"
#include "apmod/mod_index.hpp"
#include "apmod/mod_store.hpp"
#include "apmod/player_log.hpp"
#include "apmod/presets.hpp"

#include <chrono>
#include <cstdlib>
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
        static int seq = 0;
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("apmod_test_" + std::to_string(stamp) + "_" + std::to_string(++seq));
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

static const apmod::IndexedMod* find_indexed(const apmod::LibraryIndex& idx, const std::string& name) {
    for (const auto& m : idx.mods) {
        if (m.info.name == name) return &m;
    }
    return nullptr;
}

static bool has_diag(const apmod::IndexedMod& m, apmod::DiagnosticCode code) {
    for (const auto& d : m.diagnostics) {
        if (d.code == code) return true;
    }
    return false;
}

static void test_player_log() {
    TempDir tmp;
    const auto path = tmp.path / "Player.log";
    CHECK(!apmod::detect_direct3d(path).ok);
    auto detect = [&](const std::string& log) {
        write_text(path, log);
        return apmod::detect_direct3d(path);
    };

    const std::string dx12 = "\xEF\xBB\xBF" "Direct3D:\r\n    Version:  Direct3D 12 [level 12.1]\r\n";
    const std::string dx11 = "Direct3D:\n\tVersion: Direct3D 11.0 [level 12.0]\n";
    auto result = detect(dx12 + "Renderer: GPU\nD3D11 supported\n");
    CHECK(result.ok && result.value.major == 12 && result.value.line == 2);
    result = detect(dx12 + "GfxDevice: creating device client; threaded=1\n" + dx11);
    CHECK(result.ok && result.value.major == 11 && result.value.line == 5);
    result = detect(dx11 + "Direct3D:\nVersion: Direct3D 12.0");
    CHECK(result.ok && result.value.major == 12 && result.value.line == 4);

    auto live = [&](const std::string& log) {
        write_text(path, log);
        return apmod::detect_direct3d(path, apmod::LogMode::Live);
    };
    CHECK(!live("").ok);
    CHECK(!live("Direct3D:\nVersion: Direct3D 12").ok);
    CHECK(!live(dx12 + "GfxDevice: creat").ok);
    CHECK(!live(dx12 + "GfxDevice: creating device\n").ok);
    result = live(dx12 + dx11);
    CHECK(result.ok && result.value.major == 11 && result.value.line == 4);
    result = live(dx12);
    CHECK(result.ok && result.value.major == 12 && result.value.line == 2);
    std::atomic_bool stop{true};
    for (auto mode : {apmod::LogMode::Offline, apmod::LogMode::Live}) {
        const auto cancelled = apmod::detect_direct3d(path, mode, &stop);
        CHECK(!cancelled.ok && cancelled.error.find("cancelled") != std::string::npos);
    }
    stop = false;
    CHECK(apmod::detect_direct3d(path, apmod::LogMode::Offline, &stop).ok);
    fs::resize_file(path, 8 * 1024 * 1024 + 1);
    CHECK(!apmod::detect_direct3d(path, apmod::LogMode::Live).ok);
    CHECK(apmod::detect_direct3d(path).ok);

    CHECK(!detect("").ok);
    CHECK(!detect("-force-d3d12\nD3D12 failed\nVersion: Direct3D 12.0\n").ok);
    CHECK(!detect("Direct3D:\nRenderer: GPU\nVersion: Direct3D 12.0\n").ok);
    CHECK(!detect(dx12 + "Initialize engine version: 6000.0.1f1\n").ok);
    CHECK(!detect(dx12 + "GfxDevice: creating device client; threaded=1\n").ok);
    CHECK(!detect(dx12 + "Vulkan:\n").ok);
    CHECK(!detect(dx12 + "OpenGL:\n").ok);
    CHECK(!detect(dx12 + "Direct3D:\n").ok);
    CHECK(!detect(dx12 + "Direct3D:\nVersion: Direct3D 120\n").ok);
    CHECK(!detect("Direct3D:\nVersion: Direct3D 12.0 failed\n").ok);

    const std::string long_line(32768, ' ');
    CHECK(!detect("Direct3D:\nVersion: Direct3D 12.0" + long_line + "failed\n").ok);
    result = detect("Trace:" + long_line + "\n" + dx11);
    CHECK(result.ok && result.value.major == 11 && result.value.line == 3);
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

static void test_ini_document_parser() {
    std::string ini =
        "\xEF\xBB\xBF[Constants]\r\n"
        "global persist $swapvar = 0\r\n"
        "global $active\r\n"
        "if $swapvar == 0\r\n"
        "  $active = 1\r\n"
        "  $branch_only = 2\r\n"
        "endif\r\n"
        "\r\n"
        "[KeySwap]\r\n"
        "key = no_modifiers K\r\n"
        "back = J\r\n"
        "type = Cycle\r\n"
        "$swapvar = 0, 1\r\n"
        "\r\n"
        "[TextureOverrideBody]\r\n"
        "hash = 1A2B3C4D\r\n"
        "match_first_index = 0\r\n"
        "\r\n"
        "[ResourceBodyDiffuse]\r\n"
        "filename = Textures\\Body Diffuse.dds ; trailing comment\r\n"
        "\r\n"
        "[ResourceDynamicBuf]\r\n"
        "type = Buffer\r\n"
        "stride = 40\r\n"
        "\r\n"
        "[resourcebodydiffuse]\r\n"
        "filename = Textures\\Other.dds\r\n";

    std::istringstream ss(ini);
    auto doc = apmod::parse_ini_document(ss, "ModA", "mod.ini");

    CHECK(doc.rel_ini == "mod.ini");
    CHECK(doc.overrides.size() == 1);
    CHECK(doc.resources.size() == 2); // ResourceDynamicBuf has no filename
    if (doc.resources.size() == 2) {
        CHECK(doc.resources[0].section == "ResourceBodyDiffuse");
        CHECK(doc.resources[0].filename == "Textures\\Body Diffuse.dds");
    }
    CHECK(doc.duplicate_resources.size() == 1);
    if (doc.duplicate_resources.size() == 1) {
        CHECK(doc.duplicate_resources[0] == "resourcebodydiffuse");
    }
    CHECK(doc.keybinds.size() == 1);
    if (doc.keybinds.size() == 1) {
        CHECK(doc.keybinds[0].section == "KeySwap");
        CHECK(doc.keybinds[0].key == "no_modifiers K");
        CHECK(doc.keybinds[0].back == "J");
        CHECK(doc.keybinds[0].type == "cycle");
    }
    CHECK(doc.constants.size() == 2);
    if (doc.constants.size() == 2) {
        CHECK(doc.constants[0].name == "$swapvar");
        CHECK(doc.constants[0].default_value == "0");
        CHECK(doc.constants[0].is_persist);
        CHECK(doc.constants[1].name == "$active");
        CHECK(doc.constants[1].default_value.empty());
        CHECK(!doc.constants[1].is_persist);
    }
}

static void test_hash_catalog() {
    std::string data =
        "\xEF\xBB\xBF# comment\n"
        "; another comment\n"
        "1A2B3C4D | 今汐 | Body | Character\n"
        "5e6f7a8b | 今汐 | Head | Character | active\n"
        "deadbeef | Changli | Weapon | Weapon | deprecated:replaced in 2.1\n"
        "cafe0001 | Rover Female\n";

    std::istringstream ss(data);
    auto res = apmod::load_hash_catalog_stream(ss);
    CHECK(res.ok);
    if (!res.ok) return;

    const auto* m1 = res.value.find("1a2b3c4d");
    CHECK(m1 != nullptr);
    if (m1) {
        CHECK(m1->target == "今汐");
        CHECK(m1->part == "Body");
        CHECK(m1->category == "Character");
        CHECK(!m1->deprecated);
    }

    const auto* m2 = res.value.find("DEADBEEF");
    CHECK(m2 != nullptr);
    if (m2) {
        CHECK(m2->target == "Changli");
        CHECK(m2->deprecated);
        CHECK(m2->note == "replaced in 2.1");
    }

    const auto* m3 = res.value.find("cafe0001");
    CHECK(m3 != nullptr && m3->target == "Rover Female" && m3->part.empty());

    // Merge overrides existing entry
    std::istringstream patch("deadbeef | Changli | Weapon | Weapon | active\n");
    CHECK(apmod::merge_hash_catalog_stream(res.value, patch).ok);
    CHECK(!res.value.find("deadbeef")->deprecated);

    // Malformed line fails with error
    std::istringstream bad("not_a_valid_line\n");
    CHECK(!apmod::load_hash_catalog_stream(bad).ok);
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

    entries.push_back({"Nova", "a.ini", "TextureOverride", "ab000001", "0", "12"});
    entries.push_back({"Ember", "b.ini", "TextureOverride", "ab000001", "0", "15"});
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

static void test_mod_packages() {
    TempDir tmp;
    const auto mods = tmp.path / "Mods";
    fs::create_directory(mods);
    const std::string name = u8"星 空";
    const auto source = tmp.path / "Downloads" / fs::u8path("DISABLED_" + name);
    const auto installed = mods / source.filename();
    const auto enabled = mods / fs::u8path(name);
    const auto trash = mods / ".apmod-trash";
    const auto saved = trash / enabled.filename();
    const auto ini = source / "nested/main.INI";
    const std::string content = "[ResourceMesh]\nfilename=..\\mesh.buf\n";
    write_text(ini, content);
    write_text(source / "mesh.buf", std::string("a\0b", 3));
    write_text(source / "disabled_old/broken.ini", "[Resource]\nfilename=absent.buf\n");
    fs::create_directory(source / "empty");

    auto removed = apmod::list_removed_mods(mods);
    CHECK(removed.ok && removed.value.empty() && !fs::exists(trash));
    CHECK(apmod::install_mod(mods, source, true).ok);
    CHECK(fs::is_empty(mods));
    CHECK(apmod::install_mod(mods, source / "").ok);
    CHECK(fs::is_regular_file(ini) && fs::is_regular_file(installed / "nested/main.INI"));
    CHECK(fs::is_directory(installed / "empty") && !fs::exists(enabled));
    CHECK(fs::exists(installed / "disabled_old/broken.ini"));
    CHECK(!apmod::install_mod(mods, source).ok);
    write_text(source / "mesh.buf", "changed");
    CHECK(fs::file_size(installed / "mesh.buf") == 3);
    CHECK(apmod::set_mod_enabled(mods, name, true, {true, true}).ok && !fs::exists(enabled));
    CHECK(apmod::set_mod_enabled(mods, name, true, {false, true}).ok);
    CHECK(!apmod::install_mod(mods, source).ok);
    CHECK(apmod::uninstall_mod(mods, name, true).ok && !fs::exists(trash));
    CHECK(apmod::uninstall_mod(mods, name).ok);
    CHECK(!fs::exists(enabled) && fs::exists(saved / "mesh.buf"));
    CHECK(apmod::list_mods(mods).value.empty());
    CHECK(apmod::index_mods_dir(mods).value.mods.empty());
    CHECK(apmod::list_removed_mods(mods).value == std::vector<std::string>{name});
    CHECK(!apmod::set_mod_enabled(mods, ".apmod-trash", false).ok);
    CHECK(!apmod::uninstall_mod(mods, ".apmod-trash").ok);
    CHECK(!apmod::restore_mod(mods, "../Downloads").ok);
    CHECK(apmod::restore_mod(mods, name, true).ok && !fs::exists(installed));
    fs::create_directory(enabled);
    CHECK(!apmod::restore_mod(mods, name).ok && fs::is_empty(enabled));
    CHECK(!apmod::uninstall_mod(mods, name).ok && fs::exists(saved / "mesh.buf"));
    fs::remove(enabled);
    CHECK(apmod::restore_mod(mods, name).ok && fs::is_empty(trash));
    CHECK(fs::file_size(installed / "mesh.buf") == 3);
    CHECK(apmod::uninstall_mod(mods, installed.filename().u8string()).ok);
    CHECK(apmod::restore_mod(mods, name).ok && !fs::exists(enabled));
}

static void test_rejected_packages() {
    TempDir tmp;
    const auto mods = tmp.path / "Mods";
    const auto source = tmp.path / "Outfit";
    fs::create_directory(mods);
    fs::create_directory(source);
    auto rejected = [&] {
        CHECK(!apmod::install_mod(mods, source, true).ok);
        CHECK(!apmod::install_mod(mods, source).ok);
        CHECK(fs::is_empty(mods));
    };
    rejected();
    write_text(source / "DISABLED_skip.ini", "[TextureOverride]\nhash=12345678\n");
    rejected();
    write_text(source / "mod.ini", "unrelated content");
    rejected();
    fs::create_directory(mods / ".apmod-install");
    auto invalid = apmod::install_mod(mods, source);
    CHECK(!invalid.ok && invalid.message.find("no supported INI") != std::string::npos);
    CHECK(fs::remove(mods / ".apmod-install"));
    write_text(tmp.path / "outside.buf", "outside");
    write_text(source / "mod.ini", "[Resource]\nfilename=../outside.buf\n");
    rejected();
    write_text(source / "mod.ini", "[Resource]\nfilename=body.buf\n");
    rejected();
    write_text(source / "body.buf", "");
    rejected();
    write_text(source / "body.buf", "mesh");
    CHECK(!apmod::install_mod(mods, mods).ok);
    CHECK(!apmod::install_mod(mods, tmp.path).ok);
    CHECK(!apmod::install_mod(mods, source / "body.buf").ok);
    write_text(source / "sub/mod.ini", "[TextureOverride]\nhash=aabbccdd\n");
    CHECK(!apmod::install_mod(source, source / "sub").ok);
    CHECK(!fs::exists(source / "DISABLED_sub"));
    CHECK(!apmod::uninstall_mod(mods, "../Outfit").ok);
    CHECK(!apmod::restore_mod(mods, "Outfit").ok);
#ifndef _WIN32
    fs::create_symlink(tmp.path / "outside.buf", source / "link");
    rejected();
    fs::remove(source / "link");
    fs::create_directory_symlink(source, source / "loop");
    rejected();
    fs::remove(source / "loop");
    fs::create_directory_symlink(source, tmp.path / "Alias");
    CHECK(!apmod::install_mod(mods, tmp.path / "Alias").ok);
    CHECK(!apmod::install_mod(mods, tmp.path / "Alias" / ".").ok);
    fs::create_symlink(tmp.path / "absent", mods / "DISABLED_Outfit");
    CHECK(!apmod::install_mod(mods, source).ok);
    CHECK(fs::is_symlink(mods / "DISABLED_Outfit"));
    fs::remove(mods / "DISABLED_Outfit");
    fs::create_directory_symlink(source, mods / ".apmod-trash");
    fs::create_directory(mods / "Local");
    CHECK(!apmod::uninstall_mod(mods, "Local").ok && fs::is_directory(mods / "Local"));
    CHECK(!apmod::list_removed_mods(mods).ok && !fs::exists(source / "Local"));
    CHECK(!apmod::restore_mod(mods, "Outfit").ok);
#endif
    write_text(mods / ".apmod-install" / "keep", "unrelated");
    CHECK(!apmod::install_mod(mods, source).ok);
    CHECK(fs::exists(mods / ".apmod-install" / "keep"));
}

static void test_integrity() {
    TempDir tmp;
    const auto mods = tmp.path / "Mods";
    const auto baseline = tmp.path / fs::u8path(u8"文件 清单");
    const auto hero = fs::u8path(u8"角色");
    const auto mesh = mods / hero / "mesh.buf";
    write_text(mesh, "abc");
    write_text(mods / hero / ".hidden/inactive.ini", "");
    write_text(mods / "DISABLED_Second/sub/body.buf", std::string(131073, '\0'));
    write_text(mods / ".apmod-trash/Old/x", "ignored");
    CHECK(!apmod::save_integrity(mods, mods / hero / "bad").ok);
    CHECK(!apmod::save_integrity(mods, mods / "bad").ok);
    apmod::IntegrityProgress progress;
    progress.stop = true;
    auto saved = apmod::save_integrity(mods, baseline, &progress);
    CHECK(!saved.ok && saved.error.find("cancelled") != std::string::npos);
    CHECK(progress.files == 0 && !fs::exists(baseline));
    progress.stop = false;
    saved = apmod::save_integrity(mods, baseline, &progress);
    CHECK(saved.ok && saved.value == 3 && progress.files == 3);
    CHECK(!apmod::save_integrity(mods, baseline).ok);
    CHECK(apmod::set_mod_enabled(mods, "Second", true).ok);
    progress.stop = true;
    auto report = apmod::check_integrity(mods, baseline, &progress);
    CHECK(!report.ok && report.error.find("cancelled") != std::string::npos && progress.files == 0);
    progress.stop = false;
    report = apmod::check_integrity(mods, baseline, &progress);
    CHECK(report.ok && report.value.matches() && report.value.files == 3 && progress.files == 3);
    const auto stamp = fs::last_write_time(mesh);
    write_text(mesh, "abd");
    fs::last_write_time(mesh, stamp);
    fs::remove(mods / hero / ".hidden/inactive.ini");
    write_text(mods / "Second/new.ini", "new");
    report = apmod::check_integrity(mods, baseline);
    CHECK(report.ok && !report.value.matches());
    CHECK(report.value.modified == std::vector<std::string>{u8"角色/mesh.buf"});
    CHECK(report.value.added == std::vector<std::string>{"Second/new.ini"});
    CHECK(report.value.missing == std::vector<std::string>{u8"角色/.hidden/inactive.ini"});
    fs::create_directory(mods / "DISABLED_Second");
    CHECK(!apmod::check_integrity(mods, baseline).ok);
    fs::remove(mods / "DISABLED_Second");
#ifndef _WIN32
    fs::create_directory_symlink(tmp.path, mods / hero / "outside");
    CHECK(!apmod::save_integrity(mods, tmp.path / "linked").ok);
    CHECK(!fs::exists(tmp.path / "linked"));
    fs::remove(mods / hero / "outside");
    fs::create_directory_symlink(mods, tmp.path / "alias");
    CHECK(!apmod::save_integrity(mods, tmp.path / "alias/inside").ok);
#endif
    std::ofstream(baseline, std::ios::app | std::ios::binary) << 'x';
    CHECK(!apmod::check_integrity(mods, baseline).ok);
}

static void test_presets() {
    TempDir tmp;
    const auto data = tmp.path / fs::u8path(u8"应用 数据");
#ifdef _WIN32
    CHECK(_wputenv_s(L"APPDATA", data.c_str()) == 0);
#else
    CHECK(setenv("XDG_DATA_HOME", data.string().c_str(), 1) == 0);
#endif
    const auto mods = tmp.path / "Mods";
    const std::string ini = "[TextureOverrideBody]\nhash = 1a2b3c4d\nmatch_first_index = 0\n";
    write_text(mods / "Alpha" / "a.ini", ini);
    write_text(mods / "disabledBeta" / "b.ini", ini);
    bool can_undo = true;
    auto empty = apmod::list_presets(mods, &can_undo);
    CHECK(empty.ok && empty.value.empty() && !can_undo);
    CHECK(!fs::exists(data));
    CHECK(!apmod::save_preset(mods, "../unsafe").ok);
    CHECK(!apmod::save_preset(mods, "abc\nEND").ok);
    CHECK(!apmod::save_preset(tmp.path, "nested data").ok);
    CHECK(!apmod::undo_preset(mods).ok);
    CHECK(apmod::save_preset(mods, "First look").ok);
    CHECK(!apmod::set_mod_enabled(mods, "Beta", true, {false, true}).ok);
    CHECK(fs::exists(mods / "disabledBeta"));
    CHECK(apmod::set_mod_enabled(mods, "disabledBeta", true).ok);
    CHECK(apmod::save_preset(mods, "Both").ok);
    CHECK(apmod::set_mod_enabled(mods, "Alpha", false).ok);
    CHECK(apmod::save_preset(mods, "Second").ok);
    CHECK(apmod::save_preset(mods, "Second").ok);
    auto names = apmod::list_presets(mods / ".");
    CHECK(names.ok && names.value == std::vector<std::string>({"Both", "First look", "Second"}));
    CHECK(!apmod::apply_preset(mods, "Unknown").ok);
    auto conflict = apmod::apply_preset(mods, "Both");
    CHECK(!conflict.ok && conflict.error.find("1a2b3c4d") != std::string::npos);
    CHECK(fs::exists(mods / "DISABLED_Alpha" / "a.ini"));

    write_text(mods / "New" / "new.ini", ini);
    CHECK(!apmod::apply_preset(mods, "First look", {true}).ok);
    write_text(mods / "New" / "new.ini", "[TextureOverrideBody]\nhash=1a2b3c4d\nmatch_first_index=1\n");
    const auto asset_ini = mods / "DISABLED_Alpha/mesh.ini";
    write_text(asset_ini, "[Resource]\nfilename=../unsafe.buf\n");
    auto unsafe = apmod::apply_preset(mods, "First look", {true});
    CHECK(!unsafe.ok && unsafe.error.find("unsafe resource path") != std::string::npos);
    write_text(asset_ini, "[Resource]\nfilename=missing.buf\n");
    auto missing = apmod::apply_preset(mods, "First look");
    CHECK(!missing.ok && missing.error.find("missing.buf") != std::string::npos);
    CHECK(fs::exists(asset_ini) && fs::exists(mods / "Beta"));
    CHECK(!apmod::set_mod_enabled(mods, "Alpha", true, {false, true}).ok);
    fs::remove(asset_ini);
    auto plan = apmod::apply_preset(mods, "First look", {true});
    CHECK(plan.ok && plan.value.size() == 2);
    if (plan.value.size() == 2) {
        CHECK(plan.value[0].from == "Beta" && plan.value[0].to == "disabledBeta");
        CHECK(plan.value[1].from == "DISABLED_Alpha" && plan.value[1].to == "Alpha");
    }
    CHECK(fs::exists(mods / "Beta" / "b.ini"));
    CHECK(!apmod::undo_preset(mods).ok);
    CHECK(!apmod::save_preset(mods, "First look", false).ok);
    CHECK(apmod::set_mod_enabled(mods, "Beta", false).ok);
    auto stale = apmod::apply_preset(mods, "First look", {false, true, &plan.value});
    CHECK(!stale.ok && stale.error.find("preview") != std::string::npos);
    CHECK(fs::exists(mods / "DISABLED_Alpha") && !apmod::undo_preset(mods).ok);
    CHECK(apmod::set_mod_enabled(mods, "Beta", true).ok);
    CHECK(apmod::apply_preset(mods, "First look", {false, true, &plan.value}).ok);
    CHECK(fs::exists(mods / "New" / "new.ini"));
    CHECK(fs::exists(mods / "Alpha" / "a.ini"));
    CHECK(fs::exists(mods / "disabledBeta" / "b.ini"));
    auto noop = apmod::apply_preset(mods, "First look");
    CHECK(noop.ok && noop.value.empty());
    CHECK(apmod::list_presets(mods, &can_undo).ok && can_undo);
    auto undo = apmod::undo_preset(mods, {true, true});
    CHECK(undo.ok && undo.value.size() == 2);
    write_text(mods / "disabledBeta" / "mesh.ini", "[Resource]\nfilename=gone.dds\n");
    CHECK(apmod::undo_preset(mods, {true}).ok);
    auto unsafe_undo = apmod::undo_preset(mods, {false, true, &undo.value});
    CHECK(!unsafe_undo.ok && unsafe_undo.error.find("gone.dds") != std::string::npos);
    CHECK(fs::exists(mods / "Alpha") && fs::exists(mods / "disabledBeta"));
    fs::remove(mods / "disabledBeta" / "mesh.ini");
    CHECK(!apmod::undo_preset(mods, {false, true, &plan.value}).ok);
    CHECK(apmod::set_mod_enabled(mods, "Alpha", false).ok);
    CHECK(!apmod::undo_preset(mods).ok);
    CHECK(fs::exists(mods / "disabledBeta" / "b.ini"));
    CHECK(apmod::set_mod_enabled(mods, "Alpha", true).ok);
    CHECK(apmod::undo_preset(mods, {false, true, &undo.value}).ok);
    CHECK(apmod::list_presets(mods, &can_undo).ok && !can_undo);
    CHECK(fs::exists(mods / "Beta" / "b.ini"));
    CHECK(fs::exists(mods / "DISABLED_Alpha" / "a.ini"));
    CHECK(!apmod::undo_preset(mods).ok);

    write_text(mods / "Alpha", "not a directory");
    CHECK(!apmod::apply_preset(mods, "First look").ok);
    CHECK(fs::is_regular_file(mods / "Alpha"));
    CHECK(fs::exists(mods / "Beta"));
    fs::remove(mods / "Alpha");
    fs::create_directory(mods / "Alpha");
    CHECK(!apmod::save_preset(mods, "Ambiguous").ok);
    CHECK(!apmod::apply_preset(mods, "First look").ok);
    fs::remove(mods / "Alpha");
    fs::rename(mods / "DISABLED_Alpha", tmp.path / "detached");
    CHECK(!apmod::apply_preset(mods, "First look").ok);
    CHECK(fs::exists(mods / "Beta"));
    auto other = apmod::list_presets(tmp.path / "detached");
    CHECK(other.ok && other.value.empty());
}

static void test_preset_backup() {
    TempDir tmp;
    const auto data = tmp.path / fs::u8path(u8"应用 数据");
#ifdef _WIN32
    CHECK(_wputenv_s(L"APPDATA", data.c_str()) == 0);
#else
    CHECK(setenv("XDG_DATA_HOME", data.string().c_str(), 1) == 0);
#endif
    const auto src = tmp.path / "Original";
    const auto dst = tmp.path / "New";
    const auto backup = tmp.path / fs::u8path(u8"组合 01.apbak");
    const std::string name = u8"日常 A";
    fs::create_directories(src / "A");
    fs::create_directories(dst / "DISABLED_A");
    CHECK(!apmod::backup_presets(src, backup).ok && !fs::exists(backup));
    CHECK(apmod::save_preset(src, name).ok);
    CHECK(apmod::set_mod_enabled(src, "A", false).ok);
    CHECK(apmod::save_preset(src, "Off").ok);
    CHECK(apmod::apply_preset(src, name).ok);
    CHECK(!apmod::backup_presets(src, src / "forbidden").ok);
    CHECK(apmod::backup_presets(src, backup).ok);
    CHECK(!apmod::backup_presets(src, backup).ok);
    CHECK(!apmod::check_integrity(src, backup).ok);
    const auto file = fs::directory_iterator(data / "apmod")->path();
    auto first = apmod::restore_presets(dst, backup, {false, true});
    CHECK(first.ok && first.value.added == std::vector<std::string>({"Off", name}));
    CHECK(first.value.kept.empty() && first.value.replaced.empty() && first.value.unchanged.empty());
    CHECK(apmod::list_presets(dst).value.empty());
    const auto different = tmp.path / "Other library";
    fs::create_directory(different);
    auto redirected = apmod::restore_presets(different, backup, {true, false, &first.value});
    CHECK(!redirected.ok && redirected.error.find("preview") != std::string::npos);
    CHECK(apmod::list_presets(different).value.empty());
    const auto alternate = tmp.path / "other.apbak";
    CHECK(apmod::save_preset(src, "Off").ok && apmod::backup_presets(src, alternate).ok);
    auto swapped = apmod::restore_presets(dst, alternate, {true, false, &first.value});
    CHECK(!swapped.ok && swapped.error.find("preview") != std::string::npos);
    CHECK(apmod::list_presets(dst).value.empty());
    CHECK(apmod::restore_presets(dst, backup, {false, false, &first.value}).ok);
    CHECK(apmod::list_presets(dst).value == std::vector<std::string>({"Off", name}));
    CHECK(!apmod::undo_preset(dst).ok && fs::is_directory(dst / "DISABLED_A"));
    CHECK(apmod::apply_preset(dst, name).ok && fs::is_directory(dst / "A"));
    CHECK(apmod::save_preset(dst, "Local only").ok);
    CHECK(apmod::save_preset(dst, "Off").ok);
    CHECK(!apmod::restore_presets(dst, backup).ok);
    auto merge = apmod::restore_presets(dst, backup, {true, true});
    CHECK(merge.ok && merge.value.added.empty() && merge.value.replaced == std::vector<std::string>({"Off"}));
    CHECK(merge.value.kept == std::vector<std::string>({"Local only"}));
    CHECK(merge.value.unchanged == std::vector<std::string>({name}));
    fs::create_directory(dst / "Extra");
    CHECK(apmod::save_preset(dst, "Off").ok);
    auto stale = apmod::restore_presets(dst, backup, {true, false, &merge.value});
    CHECK(!stale.ok && stale.error.find("preview") != std::string::npos);
    CHECK(apmod::apply_preset(dst, "Off", {true}).value.empty());
    merge = apmod::restore_presets(dst, backup, {true, true});
    CHECK(merge.ok && apmod::restore_presets(dst, backup, {true, false, &merge.value}).ok);
    CHECK(apmod::list_presets(dst).value.size() == 3);
    CHECK(apmod::apply_preset(dst, "Off", {true}).value.size() == 1);
    CHECK(apmod::restore_presets(dst, backup).ok);
    CHECK(apmod::undo_preset(dst).ok && fs::is_directory(dst / "DISABLED_A"));
    CHECK(apmod::undo_preset(src).ok && fs::is_directory(src / "DISABLED_A"));

    write_text(file, "broken");
    auto repair = apmod::restore_presets(src, backup, {true, true});
    auto damaged = file;
    damaged += ".damaged";
    CHECK(repair.ok && repair.value.damaged_copy.filename() == damaged.filename() &&
          fs::equivalent(repair.value.damaged_copy.parent_path(), damaged.parent_path()) &&
          !fs::exists(damaged));
    write_text(file, "edited");
    auto changed = apmod::restore_presets(src, backup, {true, false, &repair.value});
    CHECK(!changed.ok && changed.error.find("preview") != std::string::npos && !fs::exists(damaged));
    repair = apmod::restore_presets(src, backup, {true, true});
    CHECK(repair.ok && apmod::restore_presets(src, backup, {true, false, &repair.value}).ok);
    write_text(file, "broken again");
    CHECK(!apmod::restore_presets(src, backup, {true}).ok && !apmod::list_presets(src).ok);
    std::string original;
    std::ifstream(damaged) >> original;
    CHECK(original == "edited");

    fs::resize_file(backup, fs::file_size(backup) - 1);
    CHECK(!apmod::restore_presets(dst, backup, {true}).ok);
    CHECK(apmod::list_presets(dst).value.size() == 3);
}

static void test_index_diagnostics_and_categorization() {
    TempDir tmp;

    std::istringstream cat_ss(
        "11111111 | Jinhsi | Body | Character\n"
        "22222222 | Jinhsi | Head | Character\n"
        "33333333 | Changli | Body | Character | deprecated:updated in 2.1\n");
    auto cat_res = apmod::load_hash_catalog_stream(cat_ss);
    CHECK(cat_res.ok);

    // 1. Healthy mod with opaque folder name + Windows backslash resource path + relative ../ inside mod
    write_text(tmp.path / "random_pack_01" / "sub" / "mod.ini",
               "[TextureOverrideBody]\nhash = 11111111\nmatch_first_index = 0\n"
               "[TextureOverrideHead]\nhash = 22222222\n"
               "[ResourceTex]\nfilename = ..\\Textures\\body.dds\n");
    write_text(tmp.path / "random_pack_01" / "Textures" / "body.dds", "DDS ");

    // 2. Warning mod: outdated hash + invalid hash + duplicate resource
    write_text(tmp.path / "warn_mod" / "w.ini",
               "[TextureOverrideOld]\nhash = 33333333\n"
               "[TextureOverrideBad]\nhash = not_hex!\n"
               "[ResourceDup]\nfilename = a.buf\n"
               "[resourcedup]\nfilename = a.buf\n");
    write_text(tmp.path / "warn_mod" / "a.buf", "BUF");

    // 3. Broken resource mod: missing file + traversal + Windows/POSIX absolute paths
    write_text(tmp.path / "broken_res" / "b.ini",
               "[TextureOverrideX]\nhash = 44444444\n"
               "[ResourceMissing]\nfilename = missing.dds\n"
               "[ResourceEscape]\nfilename = ../outside.dds\n"
               "[ResourceWinAbs]\nfilename = C:\\Windows\\evil.dds\n"
               "[ResourcePosixAbs]\nfilename = /etc/passwd\n");

    // 4. Empty mod
    fs::create_directories(tmp.path / "empty_mod");

    // 5. INI with no overrides
    write_text(tmp.path / "no_ov_mod" / "consts.ini",
               "[Constants]\nglobal persist $x = 0\n");

    // 6. Multi-INI mod (one resource-only INI + one override INI -> no false NoOverrides)
    write_text(tmp.path / "multi_ini" / "resources.ini",
               "[ResourceShared]\nfilename = shared.dds\n");
    write_text(tmp.path / "multi_ini" / "shared.dds", "DDS ");
    write_text(tmp.path / "multi_ini" / "main.ini",
               "[TextureOverrideMain]\nhash = 55555555\n");

    // 7. Disabled conflicting mod (should NOT trigger HashConflict while disabled)
    write_text(tmp.path / "DISABLED_alt_jinhsi" / "alt.ini",
               "[TextureOverrideBody]\nhash = 11111111\nmatch_first_index = 0\n");

    apmod::IndexOptions opts;
    opts.catalog = &cat_res.value;
    auto res = apmod::index_mods_dir(tmp.path, opts);
    CHECK(res.ok);
    if (!res.ok) return;

    const auto& idx = res.value;
    CHECK(idx.stats.total_mods == 7);
    CHECK(idx.stats.enabled_mods == 6);
    CHECK(idx.conflicts.empty());

    const auto* m1 = find_indexed(idx, "random_pack_01");
    CHECK(m1 != nullptr && m1->health == apmod::ModHealth::Healthy);
    CHECK(m1 != nullptr && m1->primary_target == "Jinhsi" && m1->category == "Character");

    const auto* m2 = find_indexed(idx, "warn_mod");
    CHECK(m2 != nullptr && m2->health == apmod::ModHealth::Warning);
    CHECK(m2 != nullptr && has_diag(*m2, apmod::DiagnosticCode::OutdatedHash));
    CHECK(m2 != nullptr && has_diag(*m2, apmod::DiagnosticCode::InvalidHash));
    CHECK(m2 != nullptr && has_diag(*m2, apmod::DiagnosticCode::DuplicateResource));
    CHECK(m2 != nullptr && m2->primary_target == "Changli");

    const auto* m3 = find_indexed(idx, "broken_res");
    CHECK(m3 != nullptr && m3->health == apmod::ModHealth::Error);
    if (m3) {
        int missing = 0, unsafe = 0;
        for (const auto& d : m3->diagnostics) {
            if (d.code == apmod::DiagnosticCode::MissingResource) missing++;
            if (d.code == apmod::DiagnosticCode::UnsafeResourcePath) unsafe++;
        }
        CHECK(missing == 1);
        CHECK(unsafe == 3);
    }

    const auto* m4 = find_indexed(idx, "empty_mod");
    CHECK(m4 != nullptr && has_diag(*m4, apmod::DiagnosticCode::EmptyMod));

    const auto* m5 = find_indexed(idx, "no_ov_mod");
    CHECK(m5 != nullptr && has_diag(*m5, apmod::DiagnosticCode::NoOverrides));

    const auto* m6 = find_indexed(idx, "multi_ini");
    CHECK(m6 != nullptr && m6->health == apmod::ModHealth::Healthy);

    const auto* m7 = find_indexed(idx, "DISABLED_alt_jinhsi");
    CHECK(m7 != nullptr && !m7->info.enabled && m7->primary_target == "Jinhsi");
    CHECK(m7 != nullptr && !has_diag(*m7, apmod::DiagnosticCode::HashConflict));

    // Enable alt_jinhsi -> triggers HashConflict on both enabled mods
    CHECK(apmod::set_mod_enabled(tmp.path, "alt_jinhsi", true).ok);
    auto res2 = apmod::index_mods_dir(tmp.path, opts);
    CHECK(res2.ok);
    CHECK(res2.value.conflicts.size() == 1);
    const auto* c1 = find_indexed(res2.value, "random_pack_01");
    const auto* c2 = find_indexed(res2.value, "alt_jinhsi");
    CHECK(c1 != nullptr && c1->health == apmod::ModHealth::Error &&
          has_diag(*c1, apmod::DiagnosticCode::HashConflict));
    CHECK(c2 != nullptr && c2->health == apmod::ModHealth::Error &&
          has_diag(*c2, apmod::DiagnosticCode::HashConflict));
}

static void test_incremental_cache() {
    TempDir mods_tmp;
    TempDir cache_tmp;

    const auto data = cache_tmp.path / fs::u8path(u8"本地 缓存");
#ifdef _WIN32
    CHECK(_wputenv_s(L"LOCALAPPDATA", data.c_str()) == 0);
    const auto expected = data / "apmod" / "cache";
#else
    CHECK(setenv("XDG_CACHE_HOME", data.c_str(), 1) == 0);
    const auto expected = data / "apmod";
#endif
    const auto def_cache = apmod::default_cache_path(mods_tmp.path);
    CHECK(def_cache.parent_path() == expected);
    CHECK(apmod::default_cache_path(mods_tmp.path / ".") == def_cache);
    CHECK(!fs::exists(data));

    write_text(mods_tmp.path / "ModA" / "a.ini",
               "[Constants]\nglobal persist $coat = 1\n"
               "[KeyCoat]\nkey = K\ntype = toggle\n"
               "[TextureOverrideBody]\nhash = aaaa1111\nmatch_first_index = 0\nmatch_index_count=42\nif $active\nendif\n"
               "[ResourceBody]\nfilename = body.dds\n"
               "[resourcebody]\nfilename = body.dds\n");
    write_text(mods_tmp.path / "ModA" / "body.dds", "DDS");
    write_text(mods_tmp.path / "ModB" / "b.ini",
               "[TextureOverrideHair]\nhash = bbbb2222\n");

    apmod::IndexOptions opts;
    opts.cache_path = def_cache;

    // Cold run: 0 hits, 2 misses, cache saved
    auto cold = apmod::index_mods_dir(mods_tmp.path, opts);
    CHECK(cold.ok);
    CHECK(!cold.value.stats.cache_loaded);
    CHECK(cold.value.stats.cache_saved);
    CHECK(cold.value.stats.cache_hits == 0);
    CHECK(cold.value.stats.cache_misses == 2);
    CHECK(fs::exists(opts.cache_path));

    // Warm run: 2 hits, 0 misses, full parsed metadata preserved
    auto warm = apmod::index_mods_dir(mods_tmp.path, opts);
    CHECK(warm.ok);
    CHECK(warm.value.stats.cache_loaded);
    CHECK(warm.value.stats.cache_hits == 2);
    CHECK(warm.value.stats.cache_misses == 0);
    const auto* warm_a = find_indexed(warm.value, "ModA");
    CHECK(warm_a != nullptr && warm_a->inis.size() == 1);
    if (warm_a && warm_a->inis.size() == 1) {
        const auto& doc = warm_a->inis[0];
        CHECK(doc.overrides.size() == 1 && doc.overrides[0].hash == "aaaa1111" &&
              doc.overrides[0].index_count == "42" && !doc.overrides[0].static_match);
        CHECK(doc.resources.size() == 2);
        CHECK(doc.keybinds.size() == 1 && doc.keybinds[0].key == "K");
        CHECK(doc.constants.size() == 1 && doc.constants[0].name == "$coat" && doc.constants[0].is_persist);
        CHECK(doc.duplicate_resources.size() == 1);
        CHECK(has_diag(*warm_a, apmod::DiagnosticCode::DuplicateResource));
    }

    // Modify ModB/b.ini (different content/size) -> 1 hit (ModA), 1 miss (ModB)
    write_text(mods_tmp.path / "ModB" / "b.ini",
               "[KeyHair]\nkey = H\n"
               "[TextureOverrideHair]\nhash = cccc3333\nmatch_first_index = 120\n");
    auto inc = apmod::index_mods_dir(mods_tmp.path, opts);
    CHECK(inc.ok);
    CHECK(inc.value.stats.cache_hits == 1);
    CHECK(inc.value.stats.cache_misses == 1);
    const auto* inc_b = find_indexed(inc.value, "ModB");
    CHECK(inc_b != nullptr && inc_b->inis.size() == 1 &&
          inc_b->inis[0].overrides.size() == 1 &&
          inc_b->inis[0].overrides[0].hash == "cccc3333" &&
          inc_b->inis[0].keybinds.size() == 1);

    fs::resize_file(opts.cache_path, fs::file_size(opts.cache_path) - 4);
    auto recovered = apmod::index_mods_dir(mods_tmp.path, opts);
    CHECK(recovered.ok);
    CHECK(!recovered.value.stats.cache_loaded);
    CHECK(recovered.value.stats.cache_saved);
    CHECK(recovered.value.stats.cache_hits == 0);
    CHECK(recovered.value.stats.cache_misses == 2);

    // Force bypass cache while still rewriting it
    opts.use_cache = false;
    auto forced = apmod::index_mods_dir(mods_tmp.path, opts);
    CHECK(forced.ok);
    CHECK(!forced.value.stats.cache_loaded);
    CHECK(forced.value.stats.cache_hits == 0);
    CHECK(forced.value.stats.cache_misses == 2);
    CHECK(forced.value.stats.cache_saved);

    opts.use_cache = true;
    TempDir other;
    const auto ini = other.path / "ModB/b.ini";
    write_text(ini, "[KeyHair]\nkey = J\n[TextureOverrideHair]\nhash = dddd4444\nmatch_first_index = 120\n");
    const auto original = mods_tmp.path / "ModB/b.ini";
    CHECK(fs::file_size(original) == fs::file_size(ini));
    fs::last_write_time(ini, fs::last_write_time(original));
    auto separate = apmod::index_mods_dir(other.path, opts);
    CHECK(separate.ok && separate.value.stats.cache_hits == 0 && separate.value.stats.cache_saved);
    CHECK(separate.value.mods.size() == 1 && separate.value.mods[0].inis.size() == 1 &&
          separate.value.mods[0].inis[0].overrides.size() == 1 &&
          separate.value.mods[0].inis[0].overrides[0].hash == "dddd4444");

    auto skipped = [&](const fs::path& file) {
        opts.cache_path = file;
        auto result = apmod::index_mods_dir(mods_tmp.path, opts);
        CHECK(result.ok && result.value.stats.total_mods == 2 && !result.value.stats.cache_saved);
    };
    auto lock = def_cache;
    lock += ".lock";
    write_text(lock / "index", "busy");
    skipped(def_cache);
    CHECK(fs::file_size(lock / "index") == 4);
    skipped(mods_tmp.path / "new/index.cache");
    CHECK(!fs::exists(mods_tmp.path / "new"));
    const auto folder = cache_tmp.path / "keep";
    fs::create_directory(folder);
    skipped(folder);
    CHECK(fs::is_directory(folder));
    const auto unrelated = cache_tmp.path / "notes.txt";
    write_text(unrelated, "not a cache\n");
    skipped(unrelated);
    CHECK(fs::file_size(unrelated) == 12);
    CHECK(!fs::exists(cache_tmp.path / "notes.txt.lock"));
}

int main() {
    test_player_log();
    test_ini_parser();
    test_ini_document_parser();
    test_hash_catalog();
    test_conflict_rules();
    test_mod_store_and_dir_check();
    test_mod_packages();
    test_rejected_packages();
    test_integrity();
    test_index_diagnostics_and_categorization();
    test_incremental_cache();
    test_presets();
    test_preset_backup();

    if (g_failures > 0) {
        std::cerr << g_failures << " unit test check(s) failed.\n";
        return 1;
    }
    std::cout << "All core unit tests passed.\n";
    return 0;
}
