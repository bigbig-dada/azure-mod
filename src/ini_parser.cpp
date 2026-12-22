#include "apmod/ini_parser.hpp"
#include "text_util.hpp"

#include <fstream>

namespace fs = std::filesystem;

namespace apmod {

// shortcut: parses static hash/match_first_index lines only, ignores [Constants]/$var branches;
// upgrade when dynamic ini toggle evaluation is needed.
std::vector<OverrideEntry> parse_ini_stream(std::istream& in,
                                            const std::string& mod_name,
                                            const std::string& rel_ini) {
    std::vector<OverrideEntry> entries;
    std::string line;
    std::string cur_section;
    std::string cur_hash;
    std::string cur_first_index;
    bool in_override = false;
    bool first_line = true;

    auto flush = [&]() {
        if (in_override && !cur_hash.empty()) {
            entries.push_back({mod_name, rel_ini, cur_section, cur_hash, cur_first_index});
        }
        cur_hash.clear();
        cur_first_index.clear();
    };

    while (std::getline(in, line)) {
        if (first_line) {
            first_line = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        size_t semi = line.find(';');
        if (semi != std::string::npos) line.erase(semi);
        line = detail::trim(line);
        if (line.empty()) continue;

        if (line.front() == '[' && line.back() == ']') {
            flush();
            cur_section = detail::trim(line.substr(1, line.size() - 2));
            in_override = detail::starts_with_ci(cur_section, "TextureOverride") ||
                          detail::starts_with_ci(cur_section, "ShaderOverride");
            continue;
        }
        if (!in_override) continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = detail::to_lower_ascii(detail::trim(line.substr(0, eq)));
        std::string val = detail::trim(line.substr(eq + 1));

        if (key == "hash") {
            cur_hash = detail::to_lower_ascii(val);
        } else if (key == "match_first_index") {
            cur_first_index = val;
        }
    }
    flush();
    return entries;
}

std::vector<OverrideEntry> parse_ini_file(const fs::path& ini_path,
                                          const std::string& mod_name,
                                          const fs::path& mod_root) {
    std::ifstream in(ini_path, std::ios::binary);
    if (!in) return {};

    std::error_code ec;
    fs::path rel = fs::relative(ini_path, mod_root, ec);
    std::string rel_str = ec ? ini_path.filename().string() : rel.generic_string();
    return parse_ini_stream(in, mod_name, rel_str);
}

} // namespace apmod
