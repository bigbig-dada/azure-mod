#include "mod_files.hpp"
#include "mod_rename.hpp"
#include "apmod/mod_store.hpp"
#include "apmod/ini_parser.hpp"
#include "text_util.hpp"

#include <algorithm>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <stdio.h>
#endif

namespace fs = std::filesystem;

namespace apmod::detail {
namespace {

bool inside_mod(const fs::path& relative) {
    return !relative.empty() && !relative.has_root_path() && *relative.begin() != "..";
}

} // namespace

Status rename_new(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
#ifdef _WIN32
    if (!MoveFileW(src.c_str(), dst.c_str())) ec.assign(GetLastError(), std::system_category());
#elif defined(__linux__)
    if (renameat2(AT_FDCWD, src.c_str(), AT_FDCWD, dst.c_str(), RENAME_NOREPLACE) != 0)
        ec.assign(errno, std::generic_category());
#else
    auto available = check_available(dst);
    if (!available.ok) return available;
    fs::rename(src, dst, ec);
#endif
    if (ec) return {false, "rename failed: " + ec.message()};
    return {true, {}};
}

fs::path existing_path(const fs::path& path, std::error_code& ec) {
#ifdef _WIN32
    // MinGW's canonical() can preserve both junctions and caller-supplied filename casing.
    HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        ec.assign(GetLastError(), std::system_category());
        return {};
    }
    wchar_t buffer[32768];
    const DWORD len = GetFinalPathNameByHandleW(handle, buffer, 32768, FILE_NAME_NORMALIZED);
    const DWORD error = GetLastError();
    CloseHandle(handle);
    if (!len || len >= 32768) {
        ec.assign(len ? ERROR_FILENAME_EXCED_RANGE : error, std::system_category());
        return {};
    }
    ec.clear();
    // lexically_relative rejects the embedded drive name in extended DOS paths.
    std::wstring normalized(buffer, len);
    if (normalized.compare(0, 8, L"\\\\?\\UNC\\") == 0) normalized.replace(0, 8, L"\\\\");
    else if (normalized.compare(0, 4, L"\\\\?\\") == 0) normalized.erase(0, 4);
    return fs::path(std::move(normalized));
#else
    return fs::canonical(path, ec);
#endif
}

Result<fs::path> external_directory(const fs::path& root, fs::path dir) {
    std::error_code ec;
    fs::path suffix;
    // Resolve existing ancestors, including junctions, without creating directories during a dry run.
    while (!dir.empty() && fs::symlink_status(dir, ec).type() == fs::file_type::not_found) {
        if (dir == dir.root_path() || dir.filename() == "..") return {false, {}, "invalid data directory"};
        if (dir.has_filename() && dir.filename() != ".")
            suffix = suffix.empty() ? dir.filename() : dir.filename() / suffix;
        dir = dir.parent_path();
    }
    dir = existing_path(dir.empty() ? fs::path(".") : dir, ec);
    if (ec || !fs::is_directory(dir, ec)) return {false, {}, "cannot resolve data directory"};
    if (!suffix.empty()) dir /= suffix;
    if (inside_mod(dir.lexically_relative(root))) return {false, {}, "data directory inside mods_dir"};
    return {true, std::move(dir), {}};
}

bool is_link(const fs::path& path, std::error_code& ec) {
#ifdef _WIN32
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        ec.assign(GetLastError(), std::system_category());
        return false;
    }
    ec.clear();
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(fs::symlink_status(path, ec));
#endif
}

Result<ParsedIni> read_ini(const fs::path& root, const fs::path& relative, const std::string& mod_name) {
    const auto path = root / relative;
    std::ifstream in(path, std::ios::binary);
    if (!in) return {false, {}, "cannot open INI: " + path.u8string()};
    auto doc = parse_ini_document(in, mod_name, relative.generic_u8string());
    if (in.bad()) return {false, {}, "cannot read INI: " + path.u8string()};
    return {true, std::move(doc), {}};
}

Result<fs::path> mod_root(const fs::path& path) {
    std::error_code ec;
    const auto library = existing_path(path.parent_path(), ec);
    if (ec) return {false, {}, "cannot resolve mods directory: " + ec.message()};
    auto root = existing_path(path, ec);
    if (ec || root.parent_path() != library) return {false, {}, "invalid mod directory: " + path.u8string()};
    return {true, std::move(root), {}};
}

Result<std::vector<fs::path>> active_ini_files(const fs::path& root) {
    std::error_code ec;
    std::vector<fs::path> files;
    fs::recursive_directory_iterator it(root, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto& path = it->path();
        const auto name = path.filename().u8string();
        if (is_disabled_name(name) || (!name.empty() && name.front() == '.')) {
            it.disable_recursion_pending();
            continue;
        }
#ifdef _WIN32
        if (it->is_directory(ec)) {
            if (is_link(path, ec)) it.disable_recursion_pending();
            continue;
        }
#endif
        if (to_lower_ascii(path.extension().u8string()) != ".ini" || !it->is_regular_file(ec)) continue;
        auto rel = existing_path(path, ec).lexically_relative(root);
        if (ec) break;
        if (!inside_mod(rel)) return {false, {}, "INI outside mod directory: " + path.u8string()};
        files.push_back(std::move(rel));
    }
    if (ec) return {false, {}, "cannot scan " + root.u8string() + ": " + ec.message()};
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return {true, std::move(files), {}};
}

std::optional<DiagnosticCode> resolve_resource(const fs::path& root, const fs::path& ini_dir,
                                               std::string name, fs::path& resolved, std::uintmax_t* size) {
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.empty()) return DiagnosticCode::MissingResource;
    if (name.front() == '/' || name.find(':') != std::string::npos || name.find('\0') != std::string::npos)
        return DiagnosticCode::UnsafeResourcePath;
    fs::path rel;
    try {
        rel = (ini_dir / fs::u8path(name)).lexically_normal();
    } catch (const std::system_error&) {
        return DiagnosticCode::UnsafeResourcePath;
    }
    if (!inside_mod(rel)) return DiagnosticCode::UnsafeResourcePath;
    std::error_code ec;
    resolved = existing_path(root / rel, ec);
    if (ec) return DiagnosticCode::MissingResource;
    if (!inside_mod(resolved.lexically_relative(root))) return DiagnosticCode::UnsafeResourcePath;
    if (!fs::is_regular_file(resolved, ec)) return DiagnosticCode::MissingResource;
    const auto bytes = fs::file_size(resolved, ec);
    if (ec) return DiagnosticCode::MissingResource;
    if (!bytes) return DiagnosticCode::EmptyResource;
    if (size) *size = bytes;
    return {};
}

const char* resource_error(DiagnosticCode issue) {
    if (issue == DiagnosticCode::UnsafeResourcePath) return "unsafe resource path";
    if (issue == DiagnosticCode::EmptyResource) return "empty resource";
    return "missing resource";
}

Status validate_resources(const fs::path& root, const ParsedIni& doc) {
    const auto ini_dir = fs::u8path(doc.rel_ini).parent_path();
    for (const auto& ref : doc.resources) {
        fs::path path;
        if (auto issue = resolve_resource(root, ini_dir, ref.filename, path)) {
            return {false, std::string(resource_error(*issue)) + " in " + doc.rel_ini +
                           " [" + ref.section + "]: " + ref.filename};
        }
    }
    return {true, {}};
}

} // namespace apmod::detail
