#include "apmod/resident.hpp"
#include "apmod/ini_parser.hpp"
#include "apmod/mod_store.hpp"
#include "mod_files.hpp"
#include "text_util.hpp"

#include <fstream>
#include <limits>
#include <set>

namespace fs = std::filesystem;

namespace apmod {
namespace {

Result<const ModInfo*> resolve_mod(const std::vector<ModInfo>& mods, const std::string& name) {
    if (!is_safe_name(name)) return {false, {}, "invalid mod name: " + name};
    for (const auto& mod : mods) {
        if (mod.name == name) return {true, &mod, {}};
    }
    const ModInfo* match = nullptr;
    for (const auto& mod : mods) {
        if (mod.display_name != name) continue;
        if (match) return {false, {}, "ambiguous mod name: " + name};
        match = &mod;
    }
    if (!match) return {false, {}, "mod not found: " + name};
    return {true, match, {}};
}

} // namespace

Result<ResidentSet> preload_mods(const fs::path& mods_dir, const std::vector<std::string>& names,
                                 std::uint64_t budget_bytes) try {
    if (names.empty()) return {false, {}, "no mods selected"};
    const auto mods = list_mods(mods_dir);
    if (!mods.ok) return {false, {}, mods.error};
    std::error_code ec;

    ResidentSet set;
    std::set<fs::path> roots;
    std::set<fs::path> paths;
    std::vector<std::size_t> sizes;
    for (const auto& name : names) {
        const auto mod = resolve_mod(mods.value, name);
        if (!mod.ok) return {false, {}, mod.error};
        const auto dir = detail::mod_root(mod.value->path);
        if (!dir.ok) return {false, {}, dir.error};
        const auto& root = dir.value;
        if (!roots.insert(root).second) return {false, {}, "duplicate mod: " + name};

        const auto files = detail::active_ini_files(root);
        if (!files.ok) return {false, {}, files.error};
        PreparedMod prepared{mod.value->name, {}};
        for (const auto& rel : files.value) {
            std::ifstream ini(root / rel, std::ios::binary);
            if (!ini) return {false, {}, "cannot open INI: " + (root / rel).u8string()};
            const auto doc = parse_ini_document(ini, prepared.name, rel.generic_u8string());
            if (ini.bad()) return {false, {}, "cannot read INI: " + (root / rel).u8string()};
            for (const auto& entry : doc.overrides) {
                const auto hash = parse_draw_hash(entry.hash);
                const auto first = parse_draw_index(entry.first_index);
                const auto count = parse_draw_index(entry.index_count);
                if (!entry.static_match || !detail::starts_with_ci(entry.section, "TextureOverride") ||
                    !hash || (!entry.first_index.empty() && !first) || (!entry.index_count.empty() && !count)) {
                    ++set.skipped_overrides;
                    continue;
                }
                set.draw_rules.push_back({*hash, first, count, set.mods.size()});
            }
            for (const auto& ref : doc.resources) {
                fs::path path;
                if (auto issue = detail::resolve_resource(root, rel.parent_path(), ref.filename, path)) {
                    const std::string reason = *issue == DiagnosticCode::UnsafeResourcePath
                        ? "unsafe resource path" : "missing resource";
                    return {false, {}, reason + " in " + prepared.name + "/" + doc.rel_ini +
                                       " [" + ref.section + "]: " + ref.filename};
                }
                if (!paths.insert(path).second) continue;
                const auto size = fs::file_size(path, ec);
                if (ec || !size) return {false, {}, "empty or unreadable resource: " + path.u8string()};
                if (size > budget_bytes - set.total_bytes) {
                    return {false, {}, "resource budget exceeded at " + path.u8string()};
                }
                if (size > std::numeric_limits<std::streamsize>::max() ||
                    size > std::vector<std::uint8_t>().max_size()) {
                    return {false, {}, "resource too large: " + path.u8string()};
                }
                prepared.assets.push_back(set.assets.size());
                set.assets.push_back({std::move(path), {}, {}});
                sizes.push_back(static_cast<std::size_t>(size));
                set.total_bytes += size;
            }
        }
        if (prepared.assets.empty()) return {false, {}, "no file resources in mod: " + name};
        set.mods.push_back(std::move(prepared));
    }

    // Check the full budget before allocating or reading any asset payload.
    for (std::size_t i = 0; i < set.assets.size(); ++i) {
        auto& asset = set.assets[i];
        std::ifstream in(asset.path, std::ios::binary);
        if (!in) return {false, {}, "cannot open resource: " + asset.path.u8string()};
        asset.bytes.resize(sizes[i]);
        if (!in.read(reinterpret_cast<char*>(asset.bytes.data()), static_cast<std::streamsize>(sizes[i])) ||
            in.peek() != std::char_traits<char>::eof() || in.bad()) {
            return {false, {}, "cannot read resource or size changed: " + asset.path.u8string()};
        }
        if (detail::to_lower_ascii(asset.path.extension().u8string()) == ".dds") {
            auto image = parse_dds(asset.bytes);
            if (!image.ok) return {false, {}, asset.path.u8string() + ": " + image.error};
            asset.dds = std::move(image.value);
        }
    }
    return {true, std::move(set), {}};
} catch (const std::bad_alloc&) {
    return {false, {}, "not enough memory to preload mods"};
} catch (const fs::filesystem_error& e) {
    return {false, {}, e.what()};
}

} // namespace apmod
