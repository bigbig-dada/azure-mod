#include "apmod/ini_parser.hpp"
#include "text_util.hpp"

#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace apmod {

namespace {

enum class SectionKind {
    Other,
    Override,
    Resource,
    Key,
    Constants,
};

bool find_assignment_eq(const std::string& line, size_t& out_pos) {
    size_t pos = line.find('=');
    if (pos == std::string::npos) return false;
    if (pos + 1 < line.size() && line[pos + 1] == '=') return false;
    if (pos > 0 && (line[pos - 1] == '!' || line[pos - 1] == '<' || line[pos - 1] == '>')) {
        return false;
    }
    out_pos = pos;
    return true;
}

bool parse_constant_decl(const std::string& line, ConstantVar& out_var) {
    size_t eq = std::string::npos;
    bool has_eq = find_assignment_eq(line, eq);
    if (!has_eq && line.find('=') != std::string::npos) {
        return false; // comparison expression like ==, !=, <=, >=
    }

    std::string lhs = has_eq ? detail::trim(line.substr(0, eq)) : line;
    std::string rhs = has_eq ? detail::trim(line.substr(eq + 1)) : "";

    std::istringstream iss(lhs);
    std::string tok;
    bool saw_qualifier = false;
    bool is_persist = false;
    std::string var_name;

    while (iss >> tok) {
        std::string low = detail::to_lower_ascii(tok);
        if (var_name.empty() && (low == "global" || low == "local" || low == "persist")) {
            saw_qualifier = true;
            if (low == "persist") is_persist = true;
            continue;
        }
        if (var_name.empty() && tok.size() > 1 && tok[0] == '$') {
            var_name = tok;
            continue;
        }
        return false;
    }

    if (var_name.empty()) return false;
    // Bare "$var" without qualifier or "=" is not a declaration.
    if (!saw_qualifier && !has_eq) return false;

    out_var = {var_name, rhs, is_persist};
    return true;
}

} // namespace

// shortcut: parses static override/resource/key/constants metadata without evaluating $var control flow;
// upgrade when dynamic runtime ini expression evaluation is needed.
ParsedIni parse_ini_document(std::istream& in,
                             const std::string& mod_name,
                             const std::string& rel_ini) {
    ParsedIni doc;
    doc.rel_ini = rel_ini;

    std::string line;
    std::string cur_section;
    SectionKind kind = SectionKind::Other;

    std::string cur_hash;
    std::string cur_first_index, cur_index_count;
    bool static_match = true;
    bool has_resource_filename = false;
    std::string cur_resource_filename;
    KeybindEntry cur_keybind;
    bool has_keybind_fields = false;
    int constants_if_depth = 0;

    std::unordered_set<std::string> seen_resources;
    std::unordered_set<std::string> seen_constants;
    bool first_line = true;

    auto flush = [&]() {
        if (kind == SectionKind::Override && !cur_hash.empty()) {
            doc.overrides.push_back({mod_name, rel_ini, cur_section, cur_hash, cur_first_index,
                                     cur_index_count, static_match});
        } else if (kind == SectionKind::Resource && has_resource_filename) {
            doc.resources.push_back({cur_section, cur_resource_filename});
        } else if (kind == SectionKind::Key && has_keybind_fields) {
            doc.keybinds.push_back(cur_keybind);
        }
        cur_hash.clear();
        cur_first_index.clear();
        cur_index_count.clear();
        static_match = true;
        has_resource_filename = false;
        cur_resource_filename.clear();
        cur_keybind = {};
        has_keybind_fields = false;
        constants_if_depth = 0;
    };

    while (std::getline(in, line)) {
        if (first_line) {
            first_line = false;
            detail::strip_utf8_bom(line);
        }
        size_t semi = line.find(';');
        if (semi != std::string::npos) line.erase(semi);
        line = detail::trim(line);
        if (line.empty()) continue;

        if (line.front() == '[' && line.back() == ']') {
            flush();
            cur_section = detail::trim(line.substr(1, line.size() - 2));
            std::string low_sec = detail::to_lower_ascii(cur_section);
            if (detail::starts_with_ci(cur_section, "TextureOverride") ||
                detail::starts_with_ci(cur_section, "ShaderOverride")) {
                kind = SectionKind::Override;
            } else if (detail::starts_with_ci(cur_section, "Resource")) {
                kind = SectionKind::Resource;
                if (!seen_resources.insert(low_sec).second) {
                    doc.duplicate_resources.push_back(cur_section);
                }
            } else if (detail::starts_with_ci(cur_section, "Key")) {
                kind = SectionKind::Key;
                cur_keybind.section = cur_section;
            } else if (low_sec == "constants") {
                kind = SectionKind::Constants;
            } else {
                kind = SectionKind::Other;
            }
            continue;
        }

        if (kind == SectionKind::Other) continue;

        if (kind == SectionKind::Constants) {
            std::istringstream first_tok_ss(line);
            std::string first_tok;
            first_tok_ss >> first_tok;
            std::string low_first = detail::to_lower_ascii(first_tok);
            if (low_first == "if") {
                constants_if_depth++;
                continue;
            }
            if (low_first == "endif") {
                if (constants_if_depth > 0) constants_if_depth--;
                continue;
            }
            if (low_first == "else" || low_first == "elif" || constants_if_depth > 0) {
                continue;
            }
            ConstantVar var;
            if (parse_constant_decl(line, var)) {
                std::string low_name = detail::to_lower_ascii(var.name);
                if (seen_constants.insert(low_name).second) {
                    doc.constants.push_back(std::move(var));
                }
            }
            continue;
        }

        size_t eq = 0;
        if (!find_assignment_eq(line, eq)) {
            if (kind == SectionKind::Override) static_match = false;
            continue;
        }
        std::string key = detail::to_lower_ascii(detail::trim(line.substr(0, eq)));
        std::string val = detail::trim(line.substr(eq + 1));

        if (kind == SectionKind::Override) {
            if (key == "hash") {
                if (!cur_hash.empty() || val.empty()) static_match = false;
                cur_hash = detail::to_lower_ascii(val);
            } else if (key == "match_first_index" || key == "match_index_count") {
                auto& field = key == "match_first_index" ? cur_first_index : cur_index_count;
                if (!field.empty() || val.empty()) static_match = false;
                field = val;
            } else if (key != "handling" && key != "drawindexed" && key != "ib" &&
                       !detail::starts_with_ci(key, "vb") && !detail::starts_with_ci(key, "ps-t")) {
                // Unknown conditions must not degrade to a hash-only match.
                static_match = false;
            }
        } else if (kind == SectionKind::Resource) {
            if (key == "filename") {
                has_resource_filename = true;
                cur_resource_filename = val;
            }
        } else if (kind == SectionKind::Key) {
            if (key == "key") {
                cur_keybind.key = val;
                has_keybind_fields = true;
            } else if (key == "back") {
                cur_keybind.back = val;
                has_keybind_fields = true;
            } else if (key == "type") {
                cur_keybind.type = detail::to_lower_ascii(val);
                has_keybind_fields = true;
            }
        }
    }

    flush();
    return doc;
}

ParsedIni parse_ini_file_document(const fs::path& ini_path,
                                  const std::string& mod_name,
                                  const fs::path& mod_root) {
    std::error_code ec;
    fs::path rel = fs::relative(ini_path, mod_root, ec);
    std::string rel_str = ec ? ini_path.filename().u8string() : rel.generic_u8string();

    std::ifstream in(ini_path, std::ios::binary);
    if (!in) {
        ParsedIni empty;
        empty.rel_ini = rel_str;
        return empty;
    }
    return parse_ini_document(in, mod_name, rel_str);
}

std::vector<OverrideEntry> parse_ini_stream(std::istream& in,
                                            const std::string& mod_name,
                                            const std::string& rel_ini) {
    return parse_ini_document(in, mod_name, rel_ini).overrides;
}

std::vector<OverrideEntry> parse_ini_file(const fs::path& ini_path,
                                          const std::string& mod_name,
                                          const fs::path& mod_root) {
    return parse_ini_file_document(ini_path, mod_name, mod_root).overrides;
}

} // namespace apmod
