#include "apmod/hash_catalog.hpp"
#include "text_util.hpp"

#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace apmod {

const HashMeta* HashCatalog::find(const std::string& hash) const {
    auto it = entries.find(detail::to_lower_ascii(hash));
    if (it == entries.end()) return nullptr;
    return &it->second;
}

// shortcut: simple pipe-delimited catalog format; upgrade or add adapter if ingesting external JSON hash dumps directly.
Status merge_hash_catalog_stream(HashCatalog& catalog, std::istream& in) {
    std::string line;
    size_t line_no = 0;

    while (std::getline(in, line)) {
        line_no++;
        if (line_no == 1) detail::strip_utf8_bom(line);
        line = detail::trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        std::vector<std::string> cols;
        size_t start = 0;
        while (true) {
            size_t sep = line.find('|', start);
            if (sep == std::string::npos) {
                cols.push_back(detail::trim(line.substr(start)));
                break;
            }
            cols.push_back(detail::trim(line.substr(start, sep - start)));
            start = sep + 1;
        }

        if (cols.size() < 2 || cols[0].empty() || cols[1].empty()) {
            return {false, "catalog line " + std::to_string(line_no) +
                               ": expected 'hash | target [| part | category | status]'"};
        }

        HashMeta meta;
        meta.hash = detail::to_lower_ascii(cols[0]);
        meta.target = cols[1];
        if (cols.size() >= 3) meta.part = cols[2];
        if (cols.size() >= 4) meta.category = cols[3];
        if (cols.size() >= 5 && !cols[4].empty()) {
            std::string status = cols[4];
            if (detail::starts_with_ci(status, "deprecated")) {
                meta.deprecated = true;
                size_t colon = status.find(':');
                if (colon != std::string::npos) {
                    meta.note = detail::trim(status.substr(colon + 1));
                }
            } else if (!detail::starts_with_ci(status, "active")) {
                meta.note = status;
            }
        }

        catalog.entries[meta.hash] = std::move(meta);
    }

    return {true, ""};
}

Result<HashCatalog> load_hash_catalog_stream(std::istream& in) {
    HashCatalog catalog;
    Status st = merge_hash_catalog_stream(catalog, in);
    if (!st.ok) {
        return {false, {}, st.message};
    }
    return {true, std::move(catalog), ""};
}

Result<HashCatalog> load_hash_catalog_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {false, {}, "cannot open hash catalog: " + path.u8string()};
    }
    return load_hash_catalog_stream(in);
}

} // namespace apmod
