#include "apmod/conflict_checker.hpp"
#include "apmod/hash_catalog.hpp"
#include "apmod/integrity.hpp"
#include "apmod/mod_index.hpp"
#include "apmod/mod_store.hpp"
#include "apmod/player_log.hpp"
#include "apmod/presets.hpp"
#include "apmod/zip_archive.hpp"
#include "bench.hpp"
#ifdef _WIN32
#include "preview.hpp"
#include "apmod/unity_launch.hpp"
#endif

#include <charconv>

#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {

void print_usage(const char* prog) {
    std::cerr << "Usage:\n"
              << "  " << prog << " <mods_dir> list\n"
              << "  " << prog << " <mods_dir> check\n"
              << "  " << prog << " <player_log> check-dx12\n"
              << "  " << prog << " <unity_player.exe> launch-dx12 [--timeout <1-600 seconds>]  (Windows)\n"
              << "  " << prog << " <mods_dir> bench <mod_a> <mod_b> [--iterations <n>] [--budget-mib <n>] [--draw <hash> <first_index> <index_count>]... [--dx12 [--warp]]\n"
              << "  " << prog << " <mods_dir> preview <mod_a> <mod_b> [mod_c] [mod_d] [--warp] [--gpu-budget-mib <n>] [--bench-skin | [--pose <-1..1>] [--capture <new_dir> [--draw <hash> <first_index> <index_count> (twice)]]]  (Windows DX12)\n"
              << "  " << prog << " <mods_dir> install <source_dir> [--dry-run]\n"
              << "  " << prog << " <mods_dir> install-zip <archive.zip>\n"
              << "  " << prog << " <mods_dir> uninstall <mod_name> [--dry-run]\n"
              << "  " << prog << " <mods_dir> trash\n"
              << "  " << prog << " <mods_dir> restore <mod_name> [--dry-run]\n"
              << "  " << prog << " <mods_dir> enable <mod_name> [--check] [--dry-run]\n"
              << "  " << prog << " <mods_dir> disable <mod_name> [--dry-run]\n"
              << "  " << prog << " <mods_dir> preset list\n"
              << "  " << prog << " <mods_dir> preset save <name>\n"
              << "  " << prog << " <mods_dir> preset apply <name> [--dry-run]\n"
              << "  " << prog << " <mods_dir> preset undo [--dry-run]\n"
              << "  " << prog << " <mods_dir> preset backup <new_file>\n"
              << "  " << prog << " <mods_dir> preset restore <file> [--replace] [--dry-run]\n"
              << "  " << prog << " <mods_dir> integrity save <new_file>\n"
              << "  " << prog << " <mods_dir> integrity check <file>\n"
              << "  " << prog << " <mods_dir> scan [--catalog <file>] [--cache <file> | --no-cache]\n"
              << "  " << prog << " <mods_dir> doctor [--catalog <file>] [--cache <file> | --no-cache]\n"
              << "  " << prog << " <mods_dir> inspect <mod_name> [--catalog <file>] [--cache <file> | --no-cache]\n";
}

int read_index(int start_idx, int argc, char* argv[], const fs::path& mods_dir, apmod::LibraryIndex& index) {
    apmod::HashCatalog catalog;
    apmod::IndexOptions options;
    bool cache_option = false;

    for (int i = start_idx; i < argc; i++) {
        std::string flag = argv[i];
        if (flag == "--catalog") {
            if (i + 1 >= argc) return 2;
            auto cat_res = apmod::load_hash_catalog_file(fs::u8path(argv[++i]));
            if (!cat_res.ok) {
                std::cerr << "Error: " << cat_res.error << "\n";
                return 1;
            }
            for (auto& kv : cat_res.value.entries) {
                catalog.entries[kv.first] = std::move(kv.second);
            }
            options.catalog = &catalog;
        } else if (!cache_option && (flag == "--cache" || flag == "--no-cache")) {
            cache_option = true;
            if (flag == "--no-cache") continue;
            if (i + 1 >= argc || !argv[i + 1][0] || std::string(argv[i + 1]).find("--") == 0) return 2;
            options.cache_path = fs::u8path(argv[++i]);
        } else {
            return 2;
        }
    }
    if (!cache_option) options.cache_path = apmod::default_cache_path(mods_dir);
    auto res = apmod::index_mods_dir(mods_dir, options);
    if (!res.ok) {
        std::cerr << "Error: " << res.error << "\n";
        return 1;
    }
    if (!options.cache_path.empty() && !res.value.stats.cache_saved)
        std::cerr << "Warning: cache not updated: " << options.cache_path.u8string() << "\n";
    index = std::move(res.value);
    return 0;
}

std::string join_strings(const std::vector<std::string>& items, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); i++) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* args[]) {
    std::vector<std::string> utf8(argc);
    std::vector<char*> pointers(argc);
    for (int i = 0; i < argc; ++i) {
        utf8[i] = fs::path(args[i]).u8string();
        pointers[i] = utf8[i].data();
    }
    auto argv = pointers.data();
#else
int main(int argc, char* argv[]) {
#endif
    if (argc < 3) {
        print_usage(argv[0]);
        return 2;
    }

    const std::string cmd = argv[2];
    if ((cmd == "check-dx12" && argc == 3) || cmd == "launch-dx12") {
        apmod::Result<apmod::Direct3DVersion> res;
        if (cmd == "check-dx12") {
            res = apmod::detect_direct3d(fs::u8path(argv[1]));
        } else {
            unsigned seconds = 60;
            if (argc == 5 && std::string(argv[3]) == "--timeout") {
                const std::string text = argv[4];
                const auto end = text.data() + text.size();
                const auto parsed = std::from_chars(text.data(), end, seconds);
                if (parsed.ec != std::errc{} || parsed.ptr != end || seconds < 1 || seconds > 600) {
                    print_usage(argv[0]);
                    return 2;
                }
            } else if (argc != 3) {
                print_usage(argv[0]);
                return 2;
            }
#ifdef _WIN32
            auto launched = apmod::launch_dx12(fs::u8path(argv[1]));
            if (!launched.ok) {
                std::cerr << "Error: " << launched.error << "\n";
                return 1;
            }
            std::cout << "Launched: pid=" << launched.value.pid << " log=" << launched.value.log.u8string() << std::endl;
            res = apmod::wait_for_direct3d(launched.value, std::chrono::seconds(seconds));
#else
            std::cerr << "Error: launch-dx12 requires Windows.\n";
            return 1;
#endif
        }
        if (!res.ok) {
            std::cerr << "Error: " << res.error << "\n";
            return 1;
        }
        std::cout << "Unity: backend=D3D" << res.value.major << " line=" << res.value.line << "\n";
        if (res.value.major != 12) {
            std::cerr << "Error: Direct3D 12 is not active in this log.\n";
            return 1;
        }
        return 0;
    }

    const auto mods_dir = fs::u8path(argv[1]);
    if (cmd == "bench") {
        int rc = run_bench(argc, argv);
        if (rc == 2) print_usage(argv[0]);
        return rc;
    }

    if (cmd == "preview") {
#ifdef _WIN32
        int rc = run_preview(argc, argv);
        if (rc == 2) print_usage(argv[0]);
        return rc;
#else
        std::cerr << "Error: preview requires Windows and Direct3D 12.\n";
        return 1;
#endif
    }

    if (cmd == "list" && argc == 3) {
        auto res = apmod::list_mods(mods_dir);
        if (!res.ok) {
            std::cerr << "Error: " << res.error << "\n";
            return 1;
        }
        int on_count = 0, off_count = 0;
        for (const auto& mod : res.value) {
            if (mod.enabled) {
                std::cout << "[ON ] " << mod.name << "\n";
                on_count++;
            } else {
                std::cout << "[OFF] " << mod.name << "\n";
                off_count++;
            }
        }
        std::cout << "Total: " << res.value.size()
                  << " (ON: " << on_count << ", OFF: " << off_count << ")\n";
        return 0;
    }

    if (cmd == "check" && argc == 3) {
        auto res = apmod::check_mods_dir(mods_dir);
        if (!res.ok) {
            std::cerr << "Error: " << res.error << "\n";
            return 1;
        }
        for (const auto& c : res.value.conflicts) {
            std::cout << "[CONFLICT] hash=" << c.hash;
            if (!c.a.first_index.empty() || !c.b.first_index.empty()) {
                std::cout << " (first_index: "
                          << (c.a.first_index.empty() ? "*" : c.a.first_index) << " vs "
                          << (c.b.first_index.empty() ? "*" : c.b.first_index) << ")";
            }
            if (!c.a.index_count.empty() || !c.b.index_count.empty()) {
                std::cout << " (index_count: " << (c.a.index_count.empty() ? "*" : c.a.index_count)
                          << " vs " << (c.b.index_count.empty() ? "*" : c.b.index_count) << ")";
            }
            std::cout << "\n"
                      << "  1) " << c.a.mod_name << " -> " << c.a.rel_ini << " [" << c.a.section << "]\n"
                      << "  2) " << c.b.mod_name << " -> " << c.b.rel_ini << " [" << c.b.section << "]\n";
        }
        std::cout << "Checked " << res.value.enabled_mods << " enabled mod(s), "
                  << res.value.ini_files << " .ini file(s), "
                  << res.value.conflicts.size() << " conflict(s).\n";
        return res.value.conflicts.empty() ? 0 : 1;
    }

    if (cmd == "trash" && argc == 3) {
        auto removed = apmod::list_removed_mods(mods_dir);
        if (!removed.ok) {
            std::cerr << "Error: " << removed.error << "\n";
            return 1;
        }
        for (const auto& name : removed.value) std::cout << name << "\n";
        std::cout << "Total: " << removed.value.size() << " removed mod(s).\n";
        return 0;
    }

    if (cmd == "install-zip") {
        if (argc != 4 || !argv[3][0] || std::string(argv[3]).find("--") == 0) {
            print_usage(argv[0]);
            return 2;
        }
        auto installed = apmod::install_mod_zip(mods_dir, fs::u8path(argv[3]));
        if (!installed.ok) {
            std::cerr << "Error: " << installed.error << "\n";
            return 1;
        }
        std::cout << "Installed disabled: DISABLED_" << installed.value << "\n";
        return 0;
    }

    if (cmd == "install" || cmd == "uninstall" || cmd == "restore" || cmd == "enable" || cmd == "disable") {
        if (argc < 4 || std::string(argv[3]).find("--") == 0) {
            print_usage(argv[0]);
            return 2;
        }
        bool dry_run = false, check = false;
        for (int i = 4; i < argc; ++i) {
            const std::string flag = argv[i];
            if (flag == "--dry-run" && !dry_run) dry_run = true;
            else if (flag == "--check" && cmd == "enable" && !check) check = true;
            else {
                print_usage(argv[0]);
                return 2;
            }
        }
        apmod::Status status;
        if (cmd == "install") status = apmod::install_mod(mods_dir, fs::u8path(argv[3]), dry_run);
        else if (cmd == "uninstall") status = apmod::uninstall_mod(mods_dir, argv[3], dry_run);
        else if (cmd == "restore") status = apmod::restore_mod(mods_dir, argv[3], dry_run);
        else status = apmod::set_mod_enabled(mods_dir, argv[3], cmd == "enable", {dry_run, check});
        if (!status.ok) {
            std::cerr << "Error: " << status.message << "\n";
            return 1;
        }
        std::cout << (dry_run ? "Dry run: " : "") << status.message << "\n";
        return 0;
    }

    if (cmd == "integrity" && argc == 5 && std::string(argv[4]).find("--") != 0) {
        const std::string action = argv[3];
        const auto file = fs::u8path(argv[4]);
        if (action == "save") {
            auto saved = apmod::save_integrity(mods_dir, file);
            if (!saved.ok) {
                std::cerr << "Error: " << saved.error << "\n";
                return 1;
            }
            std::cout << "Saved SHA-256 manifest: " << saved.value << " file(s).\n";
            return 0;
        }
        if (action == "check") {
            auto result = apmod::check_integrity(mods_dir, file);
            if (!result.ok) {
                std::cerr << "Error: " << result.error << "\n";
                return 1;
            }
            const auto& report = result.value;
            for (const auto& path : report.added) std::cout << "[ADDED] " << path << "\n";
            for (const auto& path : report.modified) std::cout << "[MODIFIED] " << path << "\n";
            for (const auto& path : report.missing) std::cout << "[MISSING] " << path << "\n";
            std::cout << "Integrity: files=" << report.files << " added=" << report.added.size()
                      << " modified=" << report.modified.size() << " missing=" << report.missing.size() << "\n";
            return report.matches() ? 0 : 1;
        }
    }

    if (cmd == "preset" && argc >= 4) {
        const std::string action = argv[3];
        if (action == "list" && argc == 4) {
            auto res = apmod::list_presets(mods_dir);
            if (!res.ok) {
                std::cerr << "Error: " << res.error << "\n";
                return 1;
            }
            for (const auto& name : res.value) std::cout << name << "\n";
            std::cout << "Total: " << res.value.size() << " preset(s).\n";
            return 0;
        }
        bool has_name = argc >= 5 && std::string(argv[4]).find("--") != 0;
        if (action == "backup" && argc == 5 && has_name) {
            auto status = apmod::backup_presets(mods_dir, fs::u8path(argv[4]));
            if (!status.ok) {
                std::cerr << "Error: " << status.message << "\n";
                return 1;
            }
            std::cout << status.message << "\n";
            return 0;
        }
        if (action == "restore" && has_name) {
            bool replace = false, preview = false;
            for (int i = 5; i < argc; ++i) {
                const std::string flag = argv[i];
                if (flag == "--replace" && !replace) replace = true;
                else if (flag == "--dry-run" && !preview) preview = true;
                else {
                    print_usage(argv[0]);
                    return 2;
                }
            }
            auto result = apmod::restore_presets(mods_dir, fs::u8path(argv[4]), {replace, preview});
            if (!result.ok) {
                std::cerr << "Error: " << result.error << "\n";
                return 1;
            }
            const auto& plan = result.value;
            std::cout << (preview ? "Dry run: " : "") << "Presets: added=" << plan.added.size()
                      << " replaced=" << plan.replaced.size() << " unchanged=" << plan.unchanged.size() << '\n';
            for (const auto& name : plan.added) std::cout << "[ADD] " << name << '\n';
            for (const auto& name : plan.replaced) std::cout << "[REPLACE] " << name << '\n';
            if (!plan.damaged_copy.empty()) std::cout << "[KEEP DAMAGED] " << plan.damaged_copy.u8string() << '\n';
            return 0;
        }
        if (action == "save" && argc == 5 && has_name) {
            auto status = apmod::save_preset(mods_dir, argv[4]);
            if (!status.ok) {
                std::cerr << "Error: " << status.message << "\n";
                return 1;
            }
            std::cout << "Saved preset: " << argv[4] << "\n";
            return 0;
        }
        bool dry_run = std::string(argv[argc - 1]) == "--dry-run";
        int args = argc - (dry_run ? 1 : 0);
        if ((action == "apply" && args == 5 && has_name) || (action == "undo" && args == 4)) {
            auto res = action == "apply" ? apmod::apply_preset(mods_dir, argv[4], {dry_run})
                                         : apmod::undo_preset(mods_dir, {dry_run});
            if (!res.ok) {
                std::cerr << "Error: " << res.error << "\n";
                return 1;
            }
            for (const auto& change : res.value) {
                std::cout << change.from << " -> " << change.to << "\n";
            }
            std::cout << (dry_run ? "Dry run: " : "Changed: ") << res.value.size() << " mod(s).\n";
            return 0;
        }
    }

    if (cmd == "scan") {
        apmod::LibraryIndex idx;
        int rc = read_index(3, argc, argv, mods_dir, idx);
        if (rc == 2) print_usage(argv[0]);
        if (rc != 0) return rc;
        for (const auto& im : idx.mods) {
            size_t ov = 0, res_cnt = 0, key_cnt = 0, const_cnt = 0;
            for (const auto& doc : im.inis) {
                ov += doc.overrides.size();
                res_cnt += doc.resources.size();
                key_cnt += doc.keybinds.size();
                const_cnt += doc.constants.size();
            }
            std::cout << (im.info.enabled ? "[ON ]" : "[OFF]")
                      << "[" << apmod::to_string(im.health) << "] "
                      << im.info.name
                      << "  target=" << (im.primary_target.empty() ? "-" : im.primary_target);
            if (!im.category.empty()) std::cout << " (" << im.category << ")";
            std::cout << "  ini=" << im.inis.size()
                      << " ov=" << ov
                      << " res=" << res_cnt
                      << " key=" << key_cnt
                      << " var=" << const_cnt;
            if (!im.diagnostics.empty()) {
                std::cout << "  issues=" << im.diagnostics.size();
            }
            std::cout << "\n";
        }

        int off_mods = idx.stats.total_mods - idx.stats.enabled_mods;
        std::cout << "Summary: " << idx.stats.total_mods << " mod(s) (ON: " << idx.stats.enabled_mods
                  << ", OFF: " << off_mods << "), " << idx.stats.ini_files << " .ini, "
                  << idx.stats.error_count << " error(s), " << idx.stats.warning_count << " warning(s), "
                  << idx.conflicts.size() << " conflict(s), cache=hit:" << idx.stats.cache_hits
                  << "/miss:" << idx.stats.cache_misses << "\n";
        return 0;
    }

    if (cmd == "doctor") {
        apmod::LibraryIndex idx;
        int rc = read_index(3, argc, argv, mods_dir, idx);
        if (rc == 2) print_usage(argv[0]);
        if (rc != 0) return rc;
        for (const auto& im : idx.mods) {
            if (im.diagnostics.empty()) continue;
            std::cout << (im.info.enabled ? "[ON ] " : "[OFF] ") << im.info.name;
            if (!im.primary_target.empty()) std::cout << " (" << im.primary_target << ")";
            std::cout << ":\n";
            for (const auto& d : im.diagnostics) {
                std::cout << "  [" << apmod::to_string(d.severity) << "]"
                          << "[" << apmod::to_string(d.code) << "] ";
                if (!d.rel_ini.empty()) std::cout << d.rel_ini << ": ";
                std::cout << d.message << "\n";
            }
        }

        std::cout << "Doctor: " << idx.stats.total_mods << " mod(s), "
                  << idx.stats.error_count << " error(s), "
                  << idx.stats.warning_count << " warning(s), "
                  << idx.conflicts.size() << " conflict(s), cache=hit:"
                  << idx.stats.cache_hits << "/miss:" << idx.stats.cache_misses << "\n";
        return idx.stats.error_count == 0 ? 0 : 1;
    }

    if (cmd == "inspect" && argc >= 4) {
        const std::string query = argv[3];
        apmod::LibraryIndex idx;
        int rc = read_index(4, argc, argv, mods_dir, idx);
        if (rc == 2) print_usage(argv[0]);
        if (rc != 0) return rc;

        const apmod::IndexedMod* found = nullptr;
        for (const auto& im : idx.mods) {
            if (im.info.name == query) {
                found = &im;
                break;
            }
        }
        if (!found) {
            for (const auto& im : idx.mods) {
                if (im.info.display_name == query) {
                    found = &im;
                    break;
                }
            }
        }
        if (!found) {
            std::cerr << "Error: mod not found: " << query << "\n";
            return 1;
        }

        std::cout << "Mod: " << found->info.name
                  << " (" << (found->info.enabled ? "ON" : "OFF")
                  << ", health=" << apmod::to_string(found->health) << ")\n";
        std::cout << "Targets: "
                  << (found->targets.empty() ? "-" : join_strings(found->targets, ", "));
        if (!found->category.empty()) std::cout << " [" << found->category << "]";
        std::cout << "\n";
        std::cout << "INI files: " << found->inis.size() << "\n";

        for (const auto& doc : found->inis) {
            std::cout << "  - " << doc.rel_ini
                      << " (overrides=" << doc.overrides.size()
                      << ", resources=" << doc.resources.size()
                      << ", keybinds=" << doc.keybinds.size()
                      << ", constants=" << doc.constants.size() << ")\n";
            for (const auto& ov : doc.overrides) {
                std::cout << "      [Override] " << ov.section << " hash=" << ov.hash;
                if (!ov.first_index.empty()) std::cout << " first_index=" << ov.first_index;
                if (!ov.index_count.empty()) std::cout << " index_count=" << ov.index_count;
                std::cout << "\n";
            }
            for (const auto& r : doc.resources) {
                std::cout << "      [Resource] " << r.section << " -> " << r.filename << "\n";
            }
            for (const auto& k : doc.keybinds) {
                std::cout << "      [Key] " << k.section;
                if (!k.key.empty()) std::cout << " key=" << k.key;
                if (!k.back.empty()) std::cout << " back=" << k.back;
                if (!k.type.empty()) std::cout << " type=" << k.type;
                std::cout << "\n";
            }
            for (const auto& c : doc.constants) {
                std::cout << "      [Const] " << c.name;
                if (!c.default_value.empty()) std::cout << " = " << c.default_value;
                if (c.is_persist) std::cout << " (persist)";
                std::cout << "\n";
            }
        }

        if (found->diagnostics.empty()) {
            std::cout << "Diagnostics: none\n";
        } else {
            std::cout << "Diagnostics:\n";
            for (const auto& d : found->diagnostics) {
                std::cout << "  [" << apmod::to_string(d.severity) << "]"
                          << "[" << apmod::to_string(d.code) << "] ";
                if (!d.rel_ini.empty()) std::cout << d.rel_ini << ": ";
                std::cout << d.message << "\n";
            }
        }
        return 0;
    }

    print_usage(argv[0]);
    return 2;
}
