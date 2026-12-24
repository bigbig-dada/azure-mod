#include "apmod/presets.hpp"
#include "apmod/conflict_checker.hpp"
#include "apmod/mod_store.hpp"
#include "app_paths.hpp"
#include "mod_files.hpp"
#include "mod_rename.hpp"
#include "snapshot_io.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace apmod {
namespace {

using Snapshot = std::map<std::string, std::string>;
constexpr const char* kHeader = "APMOD_PRESETS_V1";
constexpr const char* kBackupTag = "APMOD_PRESET_BACKUP_V1";

bool valid_name(const std::string& name) {
    return is_safe_name(name) && name.front() != '.' &&
           name.find_first_of("\t\r\n") == std::string::npos;
}

bool record(Snapshot& snapshot, const std::string& folder) {
    auto key = strip_disabled_prefix(folder);
    return valid_name(key) && !is_disabled_name(key) && snapshot.emplace(key, folder).second;
}

Result<Snapshot> snapshot_mods(const std::vector<ModInfo>& mods) {
    Snapshot snapshot;
    for (const auto& mod : mods) {
        if (!record(snapshot, mod.name)) {
            return {false, {}, "invalid or ambiguous mod name: " + mod.name};
        }
    }
    return {true, std::move(snapshot), ""};
}

fs::path data_home() {
#ifdef _WIN32
    return detail::env_path("APPDATA");
#else
    fs::path base = detail::env_path("XDG_DATA_HOME");
    if (!base.empty()) return base;
    return detail::env_path("HOME") / ".local" / "share";
#endif
}

struct PresetFile {
    fs::path root, file, staging, damaged_copy;
    std::map<std::string, Snapshot> presets;
    Snapshot before, after;

    ~PresetFile() {
        if (staging.empty()) return;
        std::error_code ec;
        fs::remove(staging / "state", ec);
        fs::remove(staging, ec);
    }

    bool read(std::istream& in) {
        std::string line;
        if (!std::getline(in, line) || line != kHeader) return false;
        Snapshot* current = nullptr;
        while (std::getline(in, line)) {
            if (line == "END") return in.peek() == EOF && !in.bad();
            if (line.size() < 3 || line[1] != '\t') return false;
            auto value = line.substr(2);
            if (line[0] == 'P') {
                if (!valid_name(value)) return false;
                auto inserted = presets.try_emplace(value);
                if (!inserted.second) return false;
                current = &inserted.first->second;
            } else if (line[0] == 'M') {
                if (!current || !record(*current, value)) return false;
            } else if (line[0] == 'U') {
                auto tab = value.find('\t');
                if (tab == std::string::npos) return false;
                auto from = value.substr(0, tab);
                auto to = value.substr(tab + 1);
                if (strip_disabled_prefix(from) != strip_disabled_prefix(to) ||
                    is_disabled_name(from) == is_disabled_name(to) ||
                    !record(before, from) || !record(after, to)) return false;
            } else {
                return false;
            }
        }
        return false;
    }

    Status open(const fs::path& mods_dir, bool writing, bool recover = false) {
        std::error_code ec;
        root = detail::existing_path(mods_dir, ec);
        if (ec || !fs::is_directory(root, ec)) return {false, "invalid mods_dir: " + mods_dir.u8string()};
        const auto home = data_home();
        bool absolute = home.is_absolute();
#ifdef _WIN32
        // MinGW does not classify a UNC share as an absolute path.
        absolute = absolute || home.native().rfind(L"\\\\", 0) == 0;
#endif
        if (!absolute) return {false, "no absolute application data directory"};
        auto directory = detail::external_directory(root, home / "apmod");
        if (!directory.ok) return {false, directory.error};
        const auto& dir = directory.value;
        file = dir / (detail::library_id(root) + ".presets");

        if (writing) {
            fs::create_directories(dir, ec);
            if (ec) return {false, "cannot create preset directory: " + ec.message()};
            auto lock = file;
            lock += ".lock";
            if (!fs::create_directory(lock, ec)) return {false, "cannot lock preset file: " + lock.u8string()};
            staging = lock;
        }
        auto status = fs::symlink_status(file, ec);
        if (status.type() == fs::file_type::not_found) return {true, ""};
        if (ec || !fs::is_regular_file(status)) return {false, "invalid preset file: " + file.u8string()};
        std::ifstream in(file, std::ios::binary);
        if (in && read(in)) return {true, ""};
        if (!recover || !in.is_open() || in.bad()) return {false, "cannot read preset file: " + file.u8string()};
        damaged_copy = file;
        damaged_copy += ".damaged";
        presets.clear();
        before.clear();
        after.clear();
        return detail::check_available(damaged_copy);
    }

    void write(std::ostream& out, bool include_undo) const {
        out << kHeader << '\n';
        for (const auto& preset : presets) {
            out << "P\t" << preset.first << '\n';
            for (const auto& mod : preset.second) out << "M\t" << mod.second << '\n';
        }
        if (include_undo) {
            for (const auto& mod : before) {
                out << "U\t" << mod.second << '\t' << after.at(mod.first) << '\n';
            }
        }
        out << "END\n";
    }

    Status commit(const std::vector<ModChange>& changes) const {
        auto temp = staging / "state";
        std::ofstream out(temp, std::ios::binary);
        write(out, true);
        out.close();
        if (!out) return {false, "cannot write preset file: " + temp.u8string()};

        size_t done = 0;
        Status result;
        for (const auto& change : changes) {
            result = detail::safe_rename(root / fs::u8path(change.from), root / fs::u8path(change.to), "");
            if (!result.ok) break;
            ++done;
        }
        if (done == changes.size()) {
            std::error_code ec;
            fs::rename(temp, file, ec);
            if (!ec) return {true, ""};
            result = {false, "cannot replace preset file: " + ec.message()};
        }
        while (done > 0) {
            const auto& change = changes[--done];
            auto rollback = detail::safe_rename(root / fs::u8path(change.to), root / fs::u8path(change.from), "");
            if (!rollback.ok) result.message += "; rollback failed for " + change.to + ": " + rollback.message;
        }
        return result;
    }
};

Result<std::vector<ModChange>> switch_preset(const fs::path& mods_dir, const std::string* name,
                                           PresetSwitchOptions options) {
    PresetFile state;
    auto status = state.open(mods_dir, !options.dry_run);
    if (!status.ok) return {false, {}, status.message};
    const Snapshot* target = &state.before;
    if (name) {
        auto it = state.presets.find(*name);
        if (it == state.presets.end()) return {false, {}, "preset not found: " + *name};
        target = &it->second;
    } else if (target->empty()) {
        return {false, {}, "no preset application to undo"};
    }

    auto mods = list_mods(state.root);
    if (!mods.ok) return {false, {}, mods.error};
    auto current = snapshot_mods(mods.value);
    if (!current.ok) return {false, {}, current.error};
    for (const auto& entry : *target) {
        if (!current.value.count(entry.first)) return {false, {}, "missing mod: " + entry.first};
    }

    std::vector<ModChange> changes;
    for (auto& mod : mods.value) {
        auto it = target->find(mod.display_name);
        if (it == target->end()) continue;
        if (!name && state.after.at(mod.display_name) != mod.name) {
            return {false, {}, "mod changed since preset application: " + mod.display_name};
        }
        bool enable = !is_disabled_name(it->second);
        if (mod.enabled == enable) continue;
        status = detail::safe_rename(mod.path, state.root / fs::u8path(it->second), "", true);
        if (!status.ok) return {false, {}, status.message};
        changes.push_back({mod.name, it->second});
        mod.enabled = enable;
        mod.name = it->second;
    }
    std::stable_partition(changes.begin(), changes.end(), [](const ModChange& c) {
        return is_disabled_name(c.to);
    });
    if (options.expected && !std::equal(changes.begin(), changes.end(),
                                       options.expected->begin(), options.expected->end(),
                                       [](const ModChange& a, const ModChange& b) {
                                           return a.from == b.from && a.to == b.to;
                                       })) {
        return {false, {}, "preset changes differ from preview"};
    }
    if (name || options.check_undo) {
        // Read the existing paths, but check the enabled set as it will be after the switch.
        status = validate_selection(mods.value);
        if (!status.ok) return {false, {}, status.message};
    }
    if (!options.dry_run && !changes.empty()) {
        state.before.clear();
        state.after.clear();
        if (name) {
            for (const auto& c : changes) {
                record(state.before, c.from);
                record(state.after, c.to);
            }
        }
        status = state.commit(changes);
        if (!status.ok) return {false, {}, status.message};
    }
    return {true, std::move(changes), ""};
}

} // namespace

Result<std::vector<std::string>> list_presets(const fs::path& mods_dir, bool* can_undo) {
    PresetFile state;
    auto status = state.open(mods_dir, false);
    if (can_undo) *can_undo = status.ok && !state.before.empty();
    if (!status.ok) return {false, {}, status.message};
    std::vector<std::string> names;
    for (const auto& preset : state.presets) names.push_back(preset.first);
    return {true, std::move(names), ""};
}

Status save_preset(const fs::path& mods_dir, const std::string& name, bool replace) {
    if (!valid_name(name)) return {false, "invalid preset name: " + name};
    PresetFile state;
    auto status = state.open(mods_dir, true);
    if (!status.ok) return status;
    if (!replace && state.presets.count(name)) return {false, "preset already exists: " + name};
    auto mods = list_mods(state.root);
    if (!mods.ok) return {false, mods.error};
    auto snapshot = snapshot_mods(mods.value);
    if (!snapshot.ok) return {false, snapshot.error};
    state.presets[name] = std::move(snapshot.value);
    return state.commit({});
}

Status backup_presets(const fs::path& mods_dir, const fs::path& file) {
    PresetFile state;
    auto status = state.open(mods_dir, false);
    if (!status.ok) return status;
    if (state.presets.empty()) return {false, "no presets to back up"};
    std::ostringstream out;
    state.write(out, false);
    status = detail::write_snapshot(state.root, file, kBackupTag, out.str());
    if (!status.ok) return status;
    return {true, "Backed up: " + std::to_string(state.presets.size()) + " preset(s)."};
}

Result<PresetRestorePlan> restore_presets(const fs::path& mods_dir, const fs::path& file,
                                          PresetRestoreOptions options) {
    PresetRestorePlan plan;
    PresetFile backup;
    {
        auto snapshot = detail::read_snapshot(file, kBackupTag, &plan.backup_digest);
        if (!snapshot.ok) return {false, {}, snapshot.error};
        std::istringstream in(snapshot.value);
        if (!backup.read(in) || backup.presets.empty() || !backup.before.empty())
            return {false, {}, "invalid preset backup"};
    }
    PresetFile state;
    auto status = state.open(mods_dir, !options.dry_run, options.replace);
    if (!status.ok) return {false, {}, status.message};
    plan.library = state.root;
    plan.damaged_copy = state.damaged_copy;
    if (plan.damaged_copy.empty()) {
        std::ostringstream out;
        state.write(out, true);
        std::istringstream local(out.str());
        plan.local_digest = detail::sha256(local);
    } else {
        std::ifstream damaged(state.file, std::ios::binary);
        plan.local_digest = detail::sha256(damaged);
    }
    if (plan.local_digest.empty()) return {false, {}, "cannot checksum local presets"};
    const auto* expected = options.expected;
    if (expected && (expected->library != plan.library || expected->damaged_copy != plan.damaged_copy ||
                     expected->backup_digest != plan.backup_digest || expected->local_digest != plan.local_digest))
        return {false, {}, "presets or backup differ from preview"};

    for (const auto& preset : state.presets) {
        if (!backup.presets.count(preset.first)) plan.kept.push_back(preset.first);
    }
    for (auto& preset : backup.presets) {
        auto current = state.presets.find(preset.first);
        if (current == state.presets.end()) {
            plan.added.push_back(preset.first);
        } else if (current->second == preset.second) {
            plan.unchanged.push_back(preset.first);
            continue;
        } else {
            if (!options.replace) return {false, {}, "preset differs: " + preset.first + "; review with --replace --dry-run"};
            plan.replaced.push_back(preset.first);
        }
        state.presets[preset.first] = std::move(preset.second);
    }
    if (!options.dry_run && (!plan.added.empty() || !plan.replaced.empty())) {
        std::error_code ec;
        if (!plan.damaged_copy.empty() && !fs::copy_file(state.file, plan.damaged_copy, ec))
            return {false, {}, "cannot preserve damaged preset file: " + ec.message()};
        status = state.commit({});
        if (!status.ok) return {false, {}, status.message};
    }
    return {true, std::move(plan), {}};
}

Result<std::vector<ModChange>> apply_preset(const fs::path& mods_dir, const std::string& name,
                                            PresetSwitchOptions options) {
    return switch_preset(mods_dir, &name, options);
}

Result<std::vector<ModChange>> undo_preset(const fs::path& mods_dir, PresetSwitchOptions options) {
    return switch_preset(mods_dir, nullptr, options);
}

} // namespace apmod
