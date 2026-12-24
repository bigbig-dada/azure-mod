#include "mod_files.hpp"
#include "apmod/mod_store.hpp"
#include "text_util.hpp"

#include <algorithm>
#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace apmod::detail {
namespace {

bool inside_mod(const fs::path& relative) {
    return !relative.empty() && !relative.has_root_path() && *relative.begin() != "..";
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

} // namespace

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
            if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) it.disable_recursion_pending();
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
                                               std::string name, fs::path& resolved) {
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
    return {};
}

} // namespace apmod::detail
