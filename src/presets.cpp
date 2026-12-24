#include "apmod/presets.hpp"
#include "apmod/conflict_checker.hpp"
#include "apmod/mod_store.hpp"
#include "app_paths.hpp"
#include "mod_rename.hpp"

#include <algorithm>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace apmod {
namespace {

using Snapshot = std::map<std::string, std::string>;
constexpr const char* kHeader = "APMOD_PRESETS_V1";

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
    return detail::get_env_string("APPDATA");
#else
    fs::path base = detail::get_env_string("XDG_DATA_HOME");
    if (!base.empty()) return base;
    return fs::path(detail::get_env_string("HOME")) / ".local" / "share";
#endif
}

struct PresetFile {
    fs::path root, file, staging;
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

    Status open(const fs::path& mods_dir, bool writing) {
        std::error_code ec;
        root = fs::canonical(mods_dir, ec);
        if (ec || !fs::is_directory(root, ec)) return {false, "invalid mods_dir: " + mods_dir.u8string()};
        auto home = data_home();
        if (!home.is_absolute()) return {false, "no absolute application data directory"};
        auto dir = fs::weakly_canonical(home / "apmod", ec);
        if (ec) return {false, "cannot resolve preset directory: " + ec.message()};
        auto rel = dir.lexically_relative(root);
        if (!rel.empty() && *rel.begin() != "..") return {false, "preset directory inside mods_dir"};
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
        if (!in || !read(in)) return {false, "cannot read preset file: " + file.u8string()};
        return {true, ""};
    }

    Status commit(const std::vector<ModChange>& changes) const {
        auto temp = staging / "state";
        std::ofstream out(temp, std::ios::binary);
        out << kHeader << '\n';
        for (const auto& preset : presets) {
            out << "P\t" << preset.first << '\n';
            for (const auto& mod : preset.second) out << "M\t" << mod.second << '\n';
        }
        for (const auto& mod : before) {
            out << "U\t" << mod.second << '\t' << after.at(mod.first) << '\n';
        }
        out << "END\n";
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
                                              bool dry_run) {
    PresetFile state;
    auto status = state.open(mods_dir, !dry_run);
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
    if (name) {
        // Read the existing paths, but check the enabled set as it will be after the switch.
        auto report = check_mods(mods.value);
        if (!report.ok) return {false, {}, report.error};
        if (!report.value.conflicts.empty()) {
            const auto& c = report.value.conflicts.front();
            return {false, {}, "hash conflict " + c.hash + ": " + c.a.mod_name + " vs " + c.b.mod_name};
        }
    }
    std::stable_partition(changes.begin(), changes.end(), [](const ModChange& c) {
        return is_disabled_name(c.to);
    });
    if (!dry_run && !changes.empty()) {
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

Result<std::vector<std::string>> list_presets(const fs::path& mods_dir) {
    PresetFile state;
    auto status = state.open(mods_dir, false);
    if (!status.ok) return {false, {}, status.message};
    std::vector<std::string> names;
    for (const auto& preset : state.presets) names.push_back(preset.first);
    return {true, std::move(names), ""};
}

Status save_preset(const fs::path& mods_dir, const std::string& name) {
    if (!valid_name(name)) return {false, "invalid preset name: " + name};
    PresetFile state;
    auto status = state.open(mods_dir, true);
    if (!status.ok) return status;
    auto mods = list_mods(state.root);
    if (!mods.ok) return {false, mods.error};
    auto snapshot = snapshot_mods(mods.value);
    if (!snapshot.ok) return {false, snapshot.error};
    state.presets[name] = std::move(snapshot.value);
    return state.commit({});
}

Result<std::vector<ModChange>> apply_preset(const fs::path& mods_dir, const std::string& name,
                                            bool dry_run) {
    return switch_preset(mods_dir, &name, dry_run);
}

Result<std::vector<ModChange>> undo_preset(const fs::path& mods_dir, bool dry_run) {
    return switch_preset(mods_dir, nullptr, dry_run);
}

} // namespace apmod
