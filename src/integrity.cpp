#include "apmod/integrity.hpp"
#include "apmod/mod_store.hpp"
#include "mod_files.hpp"
#include "snapshot_io.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace apmod {
namespace {

constexpr const char* kTag = "APMOD_INTEGRITY_V1";
using Manifest = std::map<std::string, std::string>;

bool valid_key(const std::string& key) {
    if (key.find('/') == std::string::npos || key.front() == '.' || key.back() == '/' ||
        key.find("//") != std::string::npos || key.find_first_of("\\:") != std::string::npos ||
        std::any_of(key.begin(), key.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
    const auto path = '/' + key + '/';
    return path.find("/../") == std::string::npos && path.find("/./") == std::string::npos;
}

Result<Manifest> scan(const fs::path& mods_dir, IntegrityProgress* progress) {
    auto mods = list_mods(mods_dir);
    if (!mods.ok) return {false, {}, mods.error};
    std::set<std::string> names;
    Manifest files;
    std::error_code ec;
    for (const auto& mod : mods.value) {
        if (!is_safe_name(mod.display_name) || mod.display_name.front() == '.' ||
            is_disabled_name(mod.display_name) || !names.insert(mod.display_name).second)
            return {false, {}, "invalid or ambiguous mod name: " + mod.name};
        if (detail::is_link(mod.path, ec) || ec) return {false, {}, "invalid or linked mod: " + mod.name};
        fs::recursive_directory_iterator it(mod.path, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (progress && progress->stop) return {false, {}, "integrity scan cancelled"};
            const auto& path = it->path();
            if (detail::is_link(path, ec) || ec) return {false, {}, "invalid or linked entry: " + path.u8string()};
            if (it->is_directory(ec)) continue;
            if (!it->is_regular_file(ec)) return {false, {}, "not a regular file: " + path.u8string()};
            const auto key = mod.display_name + '/' + path.lexically_relative(mod.path).generic_u8string();
            if (!valid_key(key)) return {false, {}, "unsupported file name: " + path.u8string()};
            const auto stamp = fs::last_write_time(path, ec);
            if (ec) break;
            std::ifstream in(path, std::ios::binary);
            auto checksum = detail::sha256(in, progress ? &progress->stop : nullptr);
            if (progress && progress->stop) return {false, {}, "integrity scan cancelled"};
            if (checksum.empty() || fs::last_write_time(path, ec) != stamp || ec)
                return {false, {}, "file changed or unreadable: " + key};
            files.emplace(key, std::move(checksum));
            if (progress) progress->files = files.size();
        }
        if (ec) return {false, {}, "cannot scan " + mod.name + ": " + ec.message()};
    }
    return {true, std::move(files), {}};
}

} // namespace

Result<std::size_t> save_integrity(const fs::path& mods_dir, const fs::path& file, IntegrityProgress* progress) {
    if (progress) progress->files = 0;
    auto files = scan(mods_dir, progress);
    if (!files.ok) return {false, 0, files.error};
    std::ostringstream out;
    for (const auto& item : files.value) out << item.second << '\t' << item.first << '\n';
    if (progress && progress->stop) return {false, 0, "integrity scan cancelled"};
    auto status = detail::write_snapshot(mods_dir, file, kTag, out.str());
    if (!status.ok) return {false, 0, status.message};
    return {true, files.value.size(), {}};
}

Result<IntegrityReport> check_integrity(const fs::path& mods_dir, const fs::path& file, IntegrityProgress* progress) {
    if (progress) progress->files = 0;
    auto snapshot = detail::read_snapshot(file, kTag);
    if (!snapshot.ok) return {false, {}, snapshot.error};
    std::istringstream in(snapshot.value);
    Manifest expected;
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() <= 65 || line[64] != '\t' || line.find_first_not_of("0123456789abcdef") != 64 ||
            !valid_key(line.substr(65)) || !expected.emplace(line.substr(65), line.substr(0, 64)).second)
            return {false, {}, "invalid integrity manifest"};
    }
    auto current = scan(mods_dir, progress);
    if (!current.ok) return {false, {}, current.error};
    if (progress && progress->stop) return {false, {}, "integrity scan cancelled"};
    IntegrityReport report;
    report.files = current.value.size();
    for (const auto& item : current.value) {
        auto found = expected.find(item.first);
        if (found == expected.end()) {
            report.added.push_back(item.first);
        } else {
            if (found->second != item.second) report.modified.push_back(item.first);
            expected.erase(found);
        }
    }
    for (const auto& item : expected) report.missing.push_back(item.first);
    return {true, std::move(report), {}};
}

} // namespace apmod
