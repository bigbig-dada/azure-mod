#include "apmod/mod_index.hpp"
#include "apmod/conflict_checker.hpp"
#include "apmod/draw_matcher.hpp"
#include "apmod/mod_store.hpp"
#include "app_paths.hpp"
#include "mod_files.hpp"
#include "mod_rename.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace apmod {

namespace {

constexpr const char* kCacheHeader = "APMOD_INDEX_V3";

struct CachedIniEntry {
    std::uintmax_t file_size = 0;
    std::int64_t mtime_ticks = 0;
    ParsedIni doc;
};

using CacheMap = std::unordered_map<std::string, CachedIniEntry>;

std::string make_cache_key(const std::string& mod_name, const std::string& rel_ini) {
    std::string key;
    key.reserve(mod_name.size() + 1 + rel_ini.size());
    key.append(mod_name);
    key.push_back('\0');
    key.append(rel_ini);
    return key;
}

std::string escape_field(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '\\': out.append("\\\\"); break;
            case '\t': out.append("\\t"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

bool unescape_field(const std::string& s, std::string& out) {
    out.clear();
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '\\') {
            out.push_back(s[i]);
            continue;
        }
        if (i + 1 >= s.size()) return false;
        char next = s[++i];
        switch (next) {
            case '\\': out.push_back('\\'); break;
            case 't': out.push_back('\t'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            default: return false;
        }
    }
    return true;
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t pos = line.find('\t', start);
        if (pos == std::string::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

bool parse_u64(const std::string& s, std::uintmax_t& out) {
    if (s.empty()) return false;
    try {
        size_t idx = 0;
        unsigned long long v = std::stoull(s, &idx, 10);
        if (idx != s.size()) return false;
        out = static_cast<std::uintmax_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool parse_i64(const std::string& s, std::int64_t& out) {
    if (s.empty()) return false;
    try {
        size_t idx = 0;
        long long v = std::stoll(s, &idx, 10);
        if (idx != s.size()) return false;
        out = static_cast<std::int64_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

std::string cache_header(const fs::path& file, std::ifstream& in) {
    std::error_code ec;
    if (detail::is_link(file, ec) || ec || !fs::is_regular_file(file, ec)) return {};
    in.open(file, std::ios::binary);
    char header[32];
    if (!in.getline(header, sizeof(header)) || in.eof()) return {};
    std::string line(header, static_cast<std::size_t>(in.gcount() - 1));
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

bool load_cache_file(const fs::path& cache_path, const std::string& library, CacheMap& out_cache) {
    std::ifstream in;
    std::string line;
    if (cache_header(cache_path, in) != kCacheHeader || !std::getline(in, line) || line != library) return false;

    CachedIniEntry* current = nullptr;
    std::string current_mod;

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "END") return in.peek() == EOF && !in.bad();
        if (line.empty()) continue;

        auto parts = split_tabs(line);
        if (parts.empty()) return false;

        const std::string& tag = parts[0];
        if (tag == "F") {
            if (parts.size() != 5) return false;
            std::string mod_name, rel_ini;
            std::uintmax_t fsize = 0;
            std::int64_t mtime = 0;
            if (!unescape_field(parts[1], mod_name) ||
                !unescape_field(parts[2], rel_ini) ||
                !parse_u64(parts[3], fsize) ||
                !parse_i64(parts[4], mtime)) {
                return false;
            }
            CachedIniEntry entry;
            entry.file_size = fsize;
            entry.mtime_ticks = mtime;
            entry.doc.rel_ini = rel_ini;
            std::string key = make_cache_key(mod_name, rel_ini);
            auto& slot = out_cache[key];
            slot = std::move(entry);
            current = &slot;
            current_mod = std::move(mod_name);
        } else if (tag == "O") {
            if (!current || parts.size() != 6 || (parts[5] != "0" && parts[5] != "1")) return false;
            OverrideEntry entry{current_mod, current->doc.rel_ini, {}, {}, {}};
            if (!unescape_field(parts[1], entry.section) || !unescape_field(parts[2], entry.hash) ||
                !unescape_field(parts[3], entry.first_index) || !unescape_field(parts[4], entry.index_count))
                return false;
            entry.static_match = parts[5] == "1";
            current->doc.overrides.push_back(std::move(entry));
        } else if (tag == "R") {
            if (!current || parts.size() != 3) return false;
            std::string sec, fname;
            if (!unescape_field(parts[1], sec) || !unescape_field(parts[2], fname)) return false;
            current->doc.resources.push_back({std::move(sec), std::move(fname)});
        } else if (tag == "K") {
            if (!current || parts.size() != 5) return false;
            std::string sec, key, back, type;
            if (!unescape_field(parts[1], sec) ||
                !unescape_field(parts[2], key) ||
                !unescape_field(parts[3], back) ||
                !unescape_field(parts[4], type)) {
                return false;
            }
            current->doc.keybinds.push_back(
                {std::move(sec), std::move(key), std::move(back), std::move(type)});
        } else if (tag == "C") {
            if (!current || parts.size() != 4) return false;
            std::string name, val;
            if (!unescape_field(parts[1], name) || !unescape_field(parts[2], val)) return false;
            if (parts[3] != "0" && parts[3] != "1") return false;
            current->doc.constants.push_back({std::move(name), std::move(val), parts[3] == "1"});
        } else if (tag == "D") {
            if (!current || parts.size() != 2) return false;
            std::string dup;
            if (!unescape_field(parts[1], dup)) return false;
            current->doc.duplicate_resources.push_back(std::move(dup));
        } else {
            return false;
        }
    }

    return false;
}

struct FreshCacheItem {
    std::string mod_name;
    CachedIniEntry entry;
};

bool publish_cache(const fs::path& temp, const fs::path& file) {
    std::error_code ec;
    if (fs::symlink_status(file, ec).type() == fs::file_type::not_found)
        return detail::rename_new(temp, file).ok;
    std::ifstream in;
    const auto header = cache_header(file, in);
    if (header != kCacheHeader && header != "APMOD_INDEX_V2" && header != "APMOD_INDEX_V1") return false;
    in.close();
    fs::rename(temp, file, ec);
    return !ec;
}

bool save_cache_file(const fs::path& cache_path, const std::string& library,
                     const std::vector<FreshCacheItem>& items) {
    std::error_code ec;
    fs::create_directories(cache_path.parent_path(), ec);
    if (ec) return false;
    auto stage = cache_path;
    stage += ".lock";
    if (!fs::create_directory(stage, ec)) return false;
    const auto temp = stage / "index";
    std::ofstream out(temp, std::ios::binary);
    if (out) {
        out << kCacheHeader << '\n' << library << '\n';
        for (const auto& item : items) {
            const auto& e = item.entry;
            out << "F\t" << escape_field(item.mod_name)
                << '\t' << escape_field(e.doc.rel_ini)
                << '\t' << e.file_size
                << '\t' << e.mtime_ticks << '\n';
            for (const auto& ov : e.doc.overrides) {
                out << "O\t" << escape_field(ov.section)
                    << '\t' << escape_field(ov.hash)
                    << '\t' << escape_field(ov.first_index)
                    << '\t' << escape_field(ov.index_count) << '\t' << ov.static_match << '\n';
            }
            for (const auto& r : e.doc.resources) {
                out << "R\t" << escape_field(r.section)
                    << '\t' << escape_field(r.filename) << '\n';
            }
            for (const auto& k : e.doc.keybinds) {
                out << "K\t" << escape_field(k.section)
                    << '\t' << escape_field(k.key)
                    << '\t' << escape_field(k.back)
                    << '\t' << escape_field(k.type) << '\n';
            }
            for (const auto& c : e.doc.constants) {
                out << "C\t" << escape_field(c.name)
                    << '\t' << escape_field(c.default_value)
                    << '\t' << (c.is_persist ? '1' : '0') << '\n';
            }
            for (const auto& d : e.doc.duplicate_resources) {
                out << "D\t" << escape_field(d) << '\n';
            }
        }
        out << "END\n";
        out.close();
    }
    const bool saved = out && publish_cache(temp, cache_path);
    if (!saved) fs::remove(temp, ec);
    fs::remove(stage, ec);
    return saved;
}

} // namespace

fs::path default_cache_path(const fs::path& mods_dir) {
    using detail::env_path;
    std::error_code ec;
    const auto root = detail::existing_path(mods_dir, ec);
    if (ec) return {};
    const auto filename = "index_" + detail::library_id(root) + ".cache";

#ifdef _WIN32
    auto local_app = env_path("LOCALAPPDATA");
    if (local_app.empty()) local_app = env_path("APPDATA");
    if (!local_app.empty()) return local_app / "apmod" / "cache" / filename;
#else
    auto xdg = env_path("XDG_CACHE_HOME");
    if (!xdg.empty()) return xdg / "apmod" / filename;
    auto home = env_path("HOME");
    if (!home.empty()) return home / ".cache" / "apmod" / filename;
#endif
    return fs::temp_directory_path(ec) / "apmod_cache" / filename;
}

// shortcut: single-threaded directory scan + mtime/size incremental cache;
// upgrade to a worker thread pool if cold scans on 5k+ mods become a bottleneck.
Result<LibraryIndex> index_mods_dir(const fs::path& mods_dir, const IndexOptions& options) {
    auto mods_res = list_mods(mods_dir);
    if (!mods_res.ok) {
        return {false, {}, mods_res.error};
    }

    fs::path cache_path;
    std::string library;
    const auto& requested = options.cache_path;
    if (requested.has_filename() && is_safe_name(requested.filename().u8string())) {
        std::error_code ec;
        const auto root = detail::existing_path(mods_dir, ec);
        if (!ec) {
            auto dir = detail::external_directory(root, requested.parent_path());
            if (dir.ok) {
                cache_path = dir.value / requested.filename();
                library = detail::library_id(root);
            }
        }
    }
    CacheMap prev_cache;
    bool cache_loaded = false;
    if (options.use_cache && !cache_path.empty()) {
        cache_loaded = load_cache_file(cache_path, library, prev_cache);
        if (!cache_loaded) prev_cache.clear();
    }

    LibraryIndex index;
    index.stats.cache_loaded = cache_loaded;
    index.stats.total_mods = static_cast<int>(mods_res.value.size());

    std::vector<FreshCacheItem> fresh_cache;
    std::vector<OverrideEntry> enabled_overrides;
    std::unordered_map<std::string, size_t> mod_index_by_name;

    index.mods.reserve(mods_res.value.size());

    for (const auto& mod : mods_res.value) {
        IndexedMod im;
        im.info = mod;
        if (mod.enabled) index.stats.enabled_mods++;

        const auto dir = detail::mod_root(mod.path);
        if (!dir.ok) return {false, {}, dir.error};
        const auto& root = dir.value;
        auto files = detail::active_ini_files(root);
        if (!files.ok) return {false, {}, files.error};
        for (const auto& rel : files.value) {
            const auto rel_ini = rel.generic_u8string();
            const auto abs_path = root / rel;
            index.stats.ini_files++;

            std::error_code stat_ec;
            std::uintmax_t fsize = fs::file_size(abs_path, stat_ec);
            std::int64_t mtime_ticks = 0;
            if (!stat_ec) {
                auto ftime = fs::last_write_time(abs_path, stat_ec);
                if (!stat_ec) {
                    mtime_ticks = static_cast<std::int64_t>(ftime.time_since_epoch().count());
                }
            }

            ParsedIni doc;
            bool hit = false;
            if (cache_loaded && !stat_ec) {
                auto cit = prev_cache.find(make_cache_key(mod.name, rel_ini));
                if (cit != prev_cache.end() &&
                    cit->second.file_size == fsize &&
                    cit->second.mtime_ticks == mtime_ticks) {
                    doc = cit->second.doc;
                    hit = true;
                }
            }

            if (hit) {
                index.stats.cache_hits++;
            } else {
                index.stats.cache_misses++;
                auto parsed = detail::read_ini(root, rel, mod.name);
                if (!parsed.ok) return {false, {}, parsed.error};
                doc = std::move(parsed.value);
            }

            if (!cache_path.empty() && !stat_ec) {
                fresh_cache.push_back({mod.name, CachedIniEntry{fsize, mtime_ticks, doc}});
            }
            im.inis.push_back(std::move(doc));
        }

        // Auto-categorize via HashCatalog (unique hashes per mod so repeated sections do not skew rank).
        if (options.catalog != nullptr) {
            std::unordered_set<std::string> seen_hashes;
            std::unordered_map<std::string, int> target_counts;
            std::unordered_map<std::string, std::string> target_category;

            for (const auto& doc : im.inis) {
                for (const auto& ov : doc.overrides) {
                    if (!seen_hashes.insert(ov.hash).second) continue;
                    const HashMeta* meta = options.catalog->find(ov.hash);
                    if (!meta) continue;
                    target_counts[meta->target]++;
                    if (!meta->category.empty() && target_category[meta->target].empty()) {
                        target_category[meta->target] = meta->category;
                    }
                }
            }

            std::vector<std::pair<std::string, int>> ranked(target_counts.begin(), target_counts.end());
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
                if (a.second != b.second) return a.second > b.second;
                return a.first < b.first;
            });
            for (const auto& kv : ranked) {
                im.targets.push_back(kv.first);
            }
            if (!im.targets.empty()) {
                im.primary_target = im.targets.front();
                im.category = target_category[im.primary_target];
            }
        }

        // Per-mod health diagnostics.
        if (im.inis.empty()) {
            im.diagnostics.push_back({
                DiagnosticSeverity::Warning,
                DiagnosticCode::EmptyMod,
                mod.name,
                "",
                mod.name,
                "no active .ini files found in mod directory",
            });
        } else {
            size_t total_overrides = 0;
            for (const auto& doc : im.inis) {
                total_overrides += doc.overrides.size();

                for (const auto& dup_sec : doc.duplicate_resources) {
                    im.diagnostics.push_back({
                        DiagnosticSeverity::Warning,
                        DiagnosticCode::DuplicateResource,
                        mod.name,
                        doc.rel_ini,
                        dup_sec,
                        "duplicate resource section [" + dup_sec + "]",
                    });
                }

                for (const auto& ov : doc.overrides) {
                    if (mod.enabled) {
                        enabled_overrides.push_back(ov);
                    }
                    if (!parse_draw_hash(ov.hash)) {
                        im.diagnostics.push_back({
                            DiagnosticSeverity::Warning,
                            DiagnosticCode::InvalidHash,
                            mod.name,
                            doc.rel_ini,
                            ov.hash,
                            "invalid hash '" + ov.hash + "' in [" + ov.section +
                                "] (expected 8 or 16 hex chars)",
                        });
                    }
                    if (options.catalog != nullptr) {
                        const HashMeta* meta = options.catalog->find(ov.hash);
                        if (meta && meta->deprecated) {
                            std::string msg = "outdated hash " + ov.hash + " (" + meta->target;
                            if (!meta->part.empty()) msg += "/" + meta->part;
                            msg += ")";
                            if (!meta->note.empty()) msg += ": " + meta->note;
                            im.diagnostics.push_back({
                                DiagnosticSeverity::Warning,
                                DiagnosticCode::OutdatedHash,
                                mod.name,
                                doc.rel_ini,
                                ov.hash,
                                std::move(msg),
                            });
                        }
                    }
                }

                const auto ini_dir = fs::u8path(doc.rel_ini).parent_path();
                for (const auto& res : doc.resources) {
                    fs::path resolved;
                    auto issue = detail::resolve_resource(root, ini_dir, res.filename, resolved);
                    if (!issue) continue;
                    std::string message;
                    if (res.filename.empty()) message = "empty filename in [" + res.section + "]";
                    else if (*issue == DiagnosticCode::UnsafeResourcePath)
                        message = "unsafe resource path: " + res.filename + " ([" + res.section + "])";
                    else if (*issue == DiagnosticCode::EmptyResource)
                        message = "empty resource file '" + res.filename + "' ([" + res.section + "])";
                    else message = "missing resource file '" + res.filename + "' ([" + res.section + "])";
                    im.diagnostics.push_back({DiagnosticSeverity::Error, *issue, mod.name, doc.rel_ini,
                                              res.filename.empty() ? res.section : res.filename, std::move(message)});
                }
            }

            if (total_overrides == 0) {
                im.diagnostics.push_back({
                    DiagnosticSeverity::Warning,
                    DiagnosticCode::NoOverrides,
                    mod.name,
                    "",
                    mod.name,
                    "no [TextureOverride*] or [ShaderOverride*] hash entries found",
                });
            }
        }

        mod_index_by_name[mod.name] = index.mods.size();
        index.mods.push_back(std::move(im));
    }

    // Cross-mod hash conflicts (enabled mods only, via existing find_conflicts).
    index.conflicts = find_conflicts(enabled_overrides);
    for (const auto& c : index.conflicts) {
        auto add_conflict_diag = [&](const OverrideEntry& self, const OverrideEntry& other) {
            auto mit = mod_index_by_name.find(self.mod_name);
            if (mit == mod_index_by_name.end()) return;
            index.mods[mit->second].diagnostics.push_back({
                DiagnosticSeverity::Error,
                DiagnosticCode::HashConflict,
                self.mod_name,
                self.rel_ini,
                c.hash,
                "hash " + c.hash + " [" + self.section + "] conflicts with " +
                    other.mod_name + " (" + other.rel_ini + " [" + other.section + "])",
            });
        };
        add_conflict_diag(c.a, c.b);
        add_conflict_diag(c.b, c.a);
    }

    // Compute per-mod health roll-up and global error/warning counts.
    for (auto& im : index.mods) {
        im.health = ModHealth::Healthy;
        for (const auto& d : im.diagnostics) {
            if (d.severity == DiagnosticSeverity::Error) {
                im.health = ModHealth::Error;
                index.stats.error_count++;
            } else if (d.severity == DiagnosticSeverity::Warning) {
                if (im.health == ModHealth::Healthy) {
                    im.health = ModHealth::Warning;
                }
                index.stats.warning_count++;
            }
        }
    }

    if (!cache_path.empty()) {
        index.stats.cache_saved = save_cache_file(cache_path, library, fresh_cache);
    }

    return {true, std::move(index), ""};
}

const char* to_string(DiagnosticSeverity severity) {
    switch (severity) {
        case DiagnosticSeverity::Info: return "INFO";
        case DiagnosticSeverity::Warning: return "WARN";
        case DiagnosticSeverity::Error: return "ERROR";
    }
    return "UNKNOWN";
}

const char* to_string(DiagnosticCode code) {
    switch (code) {
        case DiagnosticCode::EmptyMod: return "empty_mod";
        case DiagnosticCode::NoOverrides: return "no_overrides";
        case DiagnosticCode::MissingResource: return "missing_resource";
        case DiagnosticCode::EmptyResource: return "empty_resource";
        case DiagnosticCode::UnsafeResourcePath: return "unsafe_resource_path";
        case DiagnosticCode::InvalidHash: return "invalid_hash";
        case DiagnosticCode::DuplicateResource: return "duplicate_resource";
        case DiagnosticCode::OutdatedHash: return "outdated_hash";
        case DiagnosticCode::HashConflict: return "hash_conflict";
    }
    return "unknown";
}

const char* to_string(ModHealth health) {
    switch (health) {
        case ModHealth::Healthy: return "OK ";
        case ModHealth::Warning: return "WRN";
        case ModHealth::Error: return "ERR";
    }
    return "UNK";
}

} // namespace apmod
