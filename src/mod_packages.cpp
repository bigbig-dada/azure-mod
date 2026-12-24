#include "apmod/mod_store.hpp"
#include "mod_files.hpp"
#include "mod_rename.hpp"

namespace fs = std::filesystem;

namespace apmod {
namespace {

bool valid_package_name(const std::string& name) {
    return is_safe_name(name) && name.front() != '.' && name.back() != '.' && name.back() != ' ' &&
           name.find_first_of("\t\r\n") == std::string::npos && !is_disabled_name(name);
}

bool contains(const fs::path& parent, const fs::path& child) {
    auto rel = child.lexically_relative(parent);
    return !rel.empty() && *rel.begin() != "..";
}

Status check_destination(const fs::path& root, const std::string& name) {
    if (!valid_package_name(name)) return {false, "invalid mod name: " + name};
    auto mods = list_mods(root);
    if (!mods.ok) return {false, mods.error};
    for (const auto& mod : mods.value) {
        if (mod.display_name == name) return {false, "mod already installed: " + mod.name};
    }
    auto available = detail::check_available(root / fs::u8path(name));
    if (!available.ok) return available;
    return detail::check_available(root / fs::u8path("DISABLED_" + name));
}

Status validate_package(const fs::path& root, const std::string& name) {
    auto files = detail::active_ini_files(root);
    if (!files.ok) return {false, files.error};
    if (files.value.empty()) return {false, "no active .ini files in: " + name};
    bool recognized = false;
    for (const auto& rel : files.value) {
        const auto parsed = detail::read_ini(root, rel, name);
        if (!parsed.ok) return {false, parsed.error};
        const auto& doc = parsed.value;
        if (!doc.overrides.empty() || !doc.resources.empty() || !doc.keybinds.empty() || !doc.constants.empty())
            recognized = true;
        auto status = detail::validate_resources(root, doc);
        if (!status.ok) return status;
    }
    if (!recognized) return {false, "no supported INI entries in: " + name};
    return {true, {}};
}

Status copy_package(const fs::path& source, const fs::path& stage, bool dry_run) {
    std::error_code ec;
    fs::recursive_directory_iterator it(source, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto& path = it->path();
        if (detail::is_link(path, ec) || ec) return {false, "invalid or linked entry: " + path.u8string()};
        const auto dest = stage / path.lexically_relative(source);
        if (it->is_directory(ec)) {
            if (!dry_run && !fs::create_directory(dest, ec))
                return {false, "cannot create directory: " + dest.u8string() + ": " + ec.message()};
        } else if (it->is_regular_file(ec)) {
            if (!dry_run && !fs::copy_file(path, dest, ec))
                return {false, "cannot copy " + path.u8string() + ": " + ec.message()};
        } else {
            return {false, "not a regular file: " + path.u8string()};
        }
    }
    if (ec) return {false, "cannot scan source: " + ec.message()};
    return {true, {}};
}

Result<fs::path> trash_directory(const fs::path& mods_dir, bool create) {
    std::error_code ec;
    if (!fs::is_directory(mods_dir, ec)) return {false, {}, "invalid mods_dir: " + mods_dir.u8string()};
    const auto trash = mods_dir / ".apmod-trash";
    if (fs::symlink_status(trash, ec).type() == fs::file_type::not_found) {
        if (!create) return {true, {}, {}};
        if (!fs::create_directory(trash, ec)) return {false, {}, "cannot create trash: " + ec.message()};
    }
    if (ec || detail::is_link(trash, ec) || ec || !fs::is_directory(trash, ec))
        return {false, {}, "invalid trash directory: " + trash.u8string()};
    return {true, trash, {}};
}

} // namespace

Status install_mod(const fs::path& mods_dir, const fs::path& source, bool dry_run) {
    std::error_code ec;
    const auto root = detail::existing_path(mods_dir, ec);
    if (ec || !fs::is_directory(root, ec)) return {false, "invalid mods_dir: " + mods_dir.u8string()};
    auto input = source;
    while (input.has_parent_path() && input != input.root_path() &&
           (!input.has_filename() || input.filename() == ".")) input = input.parent_path();
    if (detail::is_link(input, ec) || ec || !fs::is_directory(input, ec))
        return {false, "invalid or linked source directory: " + input.u8string()};
    const auto src = detail::existing_path(input, ec);
    if (ec || contains(root, src) || contains(src, root))
        return {false, "source and mods_dir must be separate directories"};
    const auto name = strip_disabled_prefix(src.filename().u8string());
    auto status = check_destination(root, name);
    if (!status.ok) return status;
    status = validate_package(src, name);
    if (!status.ok) return status;
    const auto target = root / fs::u8path("DISABLED_" + name);
    const auto stage = root / ".apmod-install";
    status = detail::check_available(stage);
    if (!status.ok) return status;
    if (!dry_run && !fs::create_directory(stage, ec))
        return {false, "cannot create staging directory: " + stage.u8string() + ": " + ec.message()};

    status = copy_package(src, stage, dry_run);
    if (status.ok && !dry_run) status = validate_package(stage, name);
    if (status.ok) status = detail::safe_rename(dry_run ? src : stage, target,
                                                "Installed disabled: " + target.filename().u8string(), dry_run);
    if (!dry_run && !status.ok) {
        fs::remove_all(stage, ec);
        if (ec) status.message += "; cannot remove staging directory: " + stage.u8string();
    }
    return status;
}

Status uninstall_mod(const fs::path& mods_dir, const std::string& name, bool dry_run) {
    auto mods = list_mods(mods_dir);
    if (!mods.ok) return {false, mods.error};
    auto selected = resolve_mod(mods.value, name);
    if (!selected.ok) return {false, selected.error};
    const auto& mod = selected.value;
    std::error_code ec;
    if (!valid_package_name(mod.display_name) || detail::is_link(mod.path, ec) || ec)
        return {false, "invalid or linked mod directory: " + mod.name};
    auto trash = trash_directory(mods_dir, !dry_run);
    if (!trash.ok) return {false, trash.error};
    const auto target = mods_dir / ".apmod-trash" / fs::u8path(mod.display_name);
    return detail::safe_rename(mod.path, target, "Moved to trash: " + mod.display_name, dry_run);
}

Result<std::vector<std::string>> list_removed_mods(const fs::path& mods_dir) {
    auto trash = trash_directory(mods_dir, false);
    if (!trash.ok) return {false, {}, trash.error};
    if (trash.value.empty()) return {true, {}, {}};
    auto mods = list_mods(trash.value);
    if (!mods.ok) return {false, {}, mods.error};
    std::vector<std::string> names;
    for (const auto& mod : mods.value) names.push_back(mod.name);
    return {true, std::move(names), {}};
}

Status restore_mod(const fs::path& mods_dir, const std::string& name, bool dry_run) {
    auto status = check_destination(mods_dir, name);
    if (!status.ok) return status;
    auto trash = trash_directory(mods_dir, false);
    if (!trash.ok) return {false, trash.error};
    if (trash.value.empty()) return {false, "not in trash: " + name};
    const auto src = trash.value / fs::u8path(name);
    std::error_code ec;
    if (detail::is_link(src, ec) || ec) return {false, "invalid or missing trash entry: " + name};
    return detail::safe_rename(src, mods_dir / fs::u8path("DISABLED_" + name),
                               "Restored disabled: DISABLED_" + name, dry_run);
}

} // namespace apmod
