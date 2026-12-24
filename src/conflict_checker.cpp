#include "apmod/conflict_checker.hpp"
#include "apmod/draw_matcher.hpp"
#include "apmod/mod_store.hpp"
#include "mod_files.hpp"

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

                const auto overlaps = [](const std::string& x, const std::string& y) {
                    const auto left = parse_draw_index(x), right = parse_draw_index(y);
                    return !left || !right || left == right;
                };
                if (overlaps(a.first_index, b.first_index) && overlaps(a.index_count, b.index_count)) {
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

    return check_mods(mods_res.value);
}

static Result<CheckReport> scan_enabled(const std::vector<ModInfo>& mods, bool check_resources) {
    CheckReport report;
    std::vector<OverrideEntry> all_entries;

    for (const auto& mod : mods) {
        if (!mod.enabled) continue;
        report.enabled_mods++;

        const auto dir = detail::mod_root(mod.path);
        if (!dir.ok) return {false, {}, dir.error};
        const auto files = detail::active_ini_files(dir.value);
        if (!files.ok) return {false, {}, files.error};
        for (const auto& rel : files.value) {
            report.ini_files++;
            auto parsed = detail::read_ini(dir.value, rel, mod.name);
            if (!parsed.ok) return {false, {}, parsed.error};
            if (check_resources) {
                auto status = detail::validate_resources(dir.value, parsed.value);
                if (!status.ok) return {false, {}, mod.name + ": " + status.message};
            }
            const auto& entries = parsed.value.overrides;
            all_entries.insert(all_entries.end(), entries.begin(), entries.end());
        }
    }

    report.conflicts = find_conflicts(all_entries);
    return {true, std::move(report), {}};
}

Result<CheckReport> check_mods(const std::vector<ModInfo>& mods) {
    return scan_enabled(mods, false);
}

Status validate_selection(const std::vector<ModInfo>& mods) {
    auto report = scan_enabled(mods, true);
    if (!report.ok) return {false, report.error};
    if (!report.value.conflicts.empty()) {
        const auto& c = report.value.conflicts.front();
        return {false, "hash conflict " + c.hash + ": " + c.a.mod_name + " vs " + c.b.mod_name};
    }
    return {true, {}};
}

} // namespace apmod
