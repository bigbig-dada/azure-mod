#include "apmod/conflict_checker.hpp"
#include "apmod/ini_parser.hpp"
#include "apmod/mod_store.hpp"
#include "text_util.hpp"

#include <algorithm>
#include <unordered_map>

namespace fs = std::filesystem;

namespace apmod {

std::vector<Conflict> find_conflicts(const std::vector<OverrideEntry>& entries) {
    std::unordered_map<std::string, std::vector<OverrideEntry>> by_hash;
    for (const auto& entry : entries) {
        if (!entry.hash.empty()) {
            by_hash[entry.hash].push_back(entry);
        }
    }

    std::vector<std::string> hashes;
    hashes.reserve(by_hash.size());
    for (const auto& kv : by_hash) hashes.push_back(kv.first);
    std::sort(hashes.begin(), hashes.end());

    std::vector<Conflict> conflicts;
    for (const auto& h : hashes) {
        auto& list = by_hash[h];
        // Sort entries so reported conflict pairs are deterministic across filesystems.
        std::sort(list.begin(), list.end(), [](const OverrideEntry& x, const OverrideEntry& y) {
            if (x.mod_name != y.mod_name) return x.mod_name < y.mod_name;
            if (x.rel_ini != y.rel_ini) return x.rel_ini < y.rel_ini;
            return x.section < y.section;
        });

        for (size_t i = 0; i < list.size(); i++) {
            for (size_t j = i + 1; j < list.size(); j++) {
                const auto& a = list[i];
                const auto& b = list[j];
                if (a.mod_name == b.mod_name) continue;

                bool idx_clash = a.first_index.empty() || b.first_index.empty() ||
                                 a.first_index == b.first_index;
                if (idx_clash) {
                    conflicts.push_back({h, a, b});
                }
            }
        }
    }
    return conflicts;
}

Result<CheckReport> check_mods_dir(const fs::path& mods_dir) {
    auto mods_res = list_mods(mods_dir);
    if (!mods_res.ok) {
        return {false, {}, mods_res.error};
    }

    CheckReport report;
    std::vector<OverrideEntry> all_entries;

    for (const auto& mod : mods_res.value) {
        if (!mod.enabled) continue;
        report.enabled_mods++;

        std::error_code ec;
        fs::recursive_directory_iterator it(mod.path, fs::directory_options::skip_permission_denied, ec);
        for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            std::string fname = it->path().filename().string();
            if (it->is_directory(ec)) {
                if (is_disabled_name(fname)) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            if (is_disabled_name(fname)) continue;
            if (detail::to_lower_ascii(it->path().extension().string()) != ".ini") continue;

            report.ini_files++;
            auto parsed = parse_ini_file(it->path(), mod.name, mod.path);
            all_entries.insert(all_entries.end(), parsed.begin(), parsed.end());
        }
    }

    report.conflicts = find_conflicts(all_entries);
    return {true, std::move(report), ""};
}

} // namespace apmod
