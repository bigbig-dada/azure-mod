#include "apmod/conflict_checker.hpp"
#include "apmod/mod_store.hpp"

#include <iostream>
#include <string>

static void print_usage(const char* prog) {
    std::cerr << "Usage:\n"
              << "  " << prog << " <mods_dir> list\n"
              << "  " << prog << " <mods_dir> check\n"
              << "  " << prog << " <mods_dir> enable <mod_name>\n"
              << "  " << prog << " <mods_dir> disable <mod_name>\n";
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 2;
    }

    const std::filesystem::path mods_dir = argv[1];
    const std::string cmd = argv[2];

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
            std::cout << "\n"
                      << "  1) " << c.a.mod_name << " -> " << c.a.rel_ini << " [" << c.a.section << "]\n"
                      << "  2) " << c.b.mod_name << " -> " << c.b.rel_ini << " [" << c.b.section << "]\n";
        }
        std::cout << "Checked " << res.value.enabled_mods << " enabled mod(s), "
                  << res.value.ini_files << " .ini file(s), "
                  << res.value.conflicts.size() << " conflict(s).\n";
        return res.value.conflicts.empty() ? 0 : 1;
    }

    if ((cmd == "enable" || cmd == "disable") && argc == 4) {
        auto status = apmod::set_mod_enabled(mods_dir, argv[3], cmd == "enable");
        if (!status.ok) {
            std::cerr << "Error: " << status.message << "\n";
            return 1;
        }
        std::cout << status.message << "\n";
        return 0;
    }

    print_usage(argv[0]);
    return 2;
}
