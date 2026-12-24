#include "apmod/zip_archive.hpp"
#include "apmod/mod_store.hpp"
#include "mod_files.hpp"
#include "text_util.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace apmod {
namespace {

using Bytes = std::vector<std::uint8_t>;

[[noreturn]] void zip_error(const std::string& message) {
    throw std::runtime_error("invalid ZIP: " + message);
}

std::uint16_t le16(const Bytes& bytes, std::size_t offset) {
    if (offset > bytes.size() || bytes.size() - offset < 2) zip_error("truncated header");
    return static_cast<std::uint16_t>(bytes[offset] | (std::uint16_t(bytes[offset + 1]) << 8));
}

std::uint32_t le32(const Bytes& bytes, std::size_t offset) {
    if (offset > bytes.size() || bytes.size() - offset < 4) zip_error("truncated header");
    return std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset + 1]) << 8) |
           (std::uint32_t(bytes[offset + 2]) << 16) | (std::uint32_t(bytes[offset + 3]) << 24);
}

bool valid_utf8(std::string_view text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (first < 0x80) continue;
        unsigned count = 0;
        std::uint32_t value = 0, minimum = 0;
        if (first >= 0xc2 && first <= 0xdf) { count = 1; value = first & 0x1f; minimum = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { count = 2; value = first & 0x0f; minimum = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { count = 3; value = first & 0x07; minimum = 0x10000; }
        else return false;
        if (count > text.size() - i) return false;
        for (unsigned j = 0; j < count; ++j) {
            const auto next = static_cast<unsigned char>(text[i++]);
            if ((next & 0xc0) != 0x80) return false;
            value = (value << 6) | (next & 0x3f);
        }
        if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    }
    return true;
}

std::string normalized_path(std::string name, bool& directory) {
    if (name.empty() || name.find('\0') != std::string::npos) zip_error("empty or NUL filename");
    if (!valid_utf8(name)) zip_error("filename is not valid UTF-8 (set the ZIP UTF-8 flag)");
    std::replace(name.begin(), name.end(), '\\', '/');
    directory = name.back() == '/';
    if (directory) name.pop_back();
    if (name.empty() || name.front() == '/' || name.find(':') != std::string::npos)
        zip_error("absolute or drive-qualified path");
    std::size_t start = 0;
    while (start < name.size()) {
        const auto end = name.find('/', start);
        const auto part = name.substr(start, end == std::string::npos ? end : end - start);
        if (part.empty() || part == "." || part == "..") zip_error("unsafe relative path");
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return name;
}

std::uint32_t crc32(const Bytes& bytes) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < values.size(); ++i) {
            std::uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
            values[i] = value;
        }
        return values;
    }();
    std::uint32_t value = 0xffffffffu;
    for (auto byte : bytes) value = table[(value ^ byte) & 0xff] ^ (value >> 8);
    return value ^ 0xffffffffu;
}

struct BitReader {
    const Bytes& bytes;
    std::size_t bit = 0;

    explicit BitReader(const Bytes& input) : bytes(input) {}
    std::uint32_t read(unsigned count) {
        if (count > 24 || bit > bytes.size() * 8 || count > bytes.size() * 8 - bit)
            zip_error("truncated DEFLATE stream");
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i, ++bit)
            value |= std::uint32_t((bytes[bit / 8] >> (bit % 8)) & 1) << i;
        return value;
    }
    void align() { bit = (bit + 7) & ~std::size_t(7); }
    const std::uint8_t* contiguous(std::size_t count) {
        align();
        if (bit % 8 || count > bytes.size() - bit / 8) zip_error("truncated stored block");
        const auto* result = bytes.data() + bit / 8;
        bit += count * 8;
        return result;
    }
};

struct Huffman {
    std::array<unsigned, 16> count{}, first_code{}, first_symbol{};
    std::vector<unsigned> symbols;

    void build(const std::vector<unsigned>& lengths, bool allow_empty = false) {
        count.fill(0);
        symbols.clear();
        for (auto length : lengths) {
            if (length > 15) zip_error("invalid DEFLATE code length");
            ++count[length];
        }
        if (count[0] == lengths.size()) {
            if (allow_empty) {
                count[0] = 0;
                return;
            }
            zip_error("empty DEFLATE Huffman tree");
        }
        count[0] = 0;
        unsigned code = 0, index = 0;
        for (unsigned length = 1; length <= 15; ++length) {
            if (count[length] > (1u << length) - code) zip_error("oversubscribed DEFLATE Huffman tree");
            first_code[length] = code;
            first_symbol[length] = index;
            index += count[length];
            code = (code + count[length]) << 1;
        }
        symbols.resize(index);
        std::array<unsigned, 16> next{};
        for (unsigned length = 1; length <= 15; ++length) next[length] = first_symbol[length];
        for (std::size_t symbol = 0; symbol < lengths.size(); ++symbol)
            if (lengths[symbol]) symbols[next[lengths[symbol]]++] = static_cast<unsigned>(symbol);
    }

    unsigned decode(BitReader& reader) const {
        unsigned code = 0;
        for (unsigned length = 1; length <= 15; ++length) {
            code = (code << 1) | reader.read(1);
            if (count[length] && code >= first_code[length] && code - first_code[length] < count[length])
                return symbols[first_symbol[length] + code - first_code[length]];
        }
        zip_error("invalid DEFLATE Huffman code");
    }
};

void fixed_trees(Huffman& literals, Huffman& distances) {
    std::vector<unsigned> lengths(288);
    for (unsigned i = 0; i < 288; ++i) lengths[i] = i <= 143 ? 8 : i <= 255 ? 9 : i <= 279 ? 7 : 8;
    literals.build(lengths);
    distances.build(std::vector<unsigned>(32, 5));
}

void dynamic_trees(BitReader& reader, Huffman& literals, Huffman& distances) {
    const unsigned literal_count = reader.read(5) + 257;
    const unsigned distance_count = reader.read(5) + 1;
    const unsigned code_count = reader.read(4) + 4;
    if (literal_count > 286 || distance_count > 32) zip_error("invalid dynamic DEFLATE tree size");
    static constexpr unsigned order[]{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::vector<unsigned> code_lengths(19);
    for (unsigned i = 0; i < code_count; ++i) code_lengths[order[i]] = reader.read(3);
    Huffman codes;
    codes.build(code_lengths);
    std::vector<unsigned> lengths;
    lengths.reserve(literal_count + distance_count);
    while (lengths.size() < literal_count + distance_count) {
        const auto symbol = codes.decode(reader);
        if (symbol <= 15) lengths.push_back(symbol);
        else if (symbol == 16) {
            if (lengths.empty()) zip_error("DEFLATE repeat has no previous code length");
            const unsigned count = reader.read(2) + 3;
            if (count > literal_count + distance_count - lengths.size()) zip_error("DEFLATE repeat overflow");
            lengths.insert(lengths.end(), count, lengths.back());
        } else if (symbol == 17) {
            const unsigned count = reader.read(3) + 3;
            if (count > literal_count + distance_count - lengths.size()) zip_error("DEFLATE zero repeat overflow");
            lengths.insert(lengths.end(), count, 0);
        } else if (symbol == 18) {
            const unsigned count = reader.read(7) + 11;
            if (count > literal_count + distance_count - lengths.size()) zip_error("DEFLATE zero repeat overflow");
            lengths.insert(lengths.end(), count, 0);
        } else zip_error("invalid code-length symbol");
    }
    if (lengths[256] == 0) zip_error("missing DEFLATE end-of-block code");
    const auto split = lengths.begin() + static_cast<std::ptrdiff_t>(literal_count);
    literals.build({lengths.begin(), split});
    distances.build({split, lengths.end()}, true);
}

Bytes inflate(const Bytes& input, std::uint32_t expected_size) {
    static constexpr unsigned length_base[]{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr unsigned length_extra[]{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                             3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr unsigned distance_base[]{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                              257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193,
                                              12289, 16385, 24577};
    static constexpr unsigned distance_extra[]{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                               7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    BitReader reader(input);
    Bytes output;
    output.reserve(expected_size);
    bool final = false;
    while (!final) {
        final = reader.read(1) != 0;
        const unsigned type = reader.read(2);
        if (type == 0) {
            reader.align();
            const auto count = reader.read(16);
            if ((count ^ reader.read(16)) != 0xffffu) zip_error("invalid stored block length");
            const auto* data = reader.contiguous(count);
            if (output.size() + count > expected_size) zip_error("stored block exceeds declared size");
            output.insert(output.end(), data, data + count);
            continue;
        }
        if (type == 3) zip_error("reserved DEFLATE block type");
        Huffman literals, distances;
        if (type == 1) fixed_trees(literals, distances);
        else dynamic_trees(reader, literals, distances);
        for (;;) {
            const auto symbol = literals.decode(reader);
            if (symbol < 256) {
                if (output.size() == expected_size) zip_error("literal exceeds declared size");
                output.push_back(static_cast<std::uint8_t>(symbol));
            } else if (symbol == 256) break;
            else {
                if (symbol > 285) zip_error("invalid DEFLATE length symbol");
                const auto index = symbol - 257;
                const unsigned length = length_base[index] + reader.read(length_extra[index]);
                const auto distance_symbol = distances.decode(reader);
                if (distance_symbol >= 30) zip_error("invalid DEFLATE distance symbol");
                const unsigned distance = distance_base[distance_symbol] + reader.read(distance_extra[distance_symbol]);
                if (distance > output.size() || length > expected_size - output.size())
                    zip_error("invalid DEFLATE back-reference distance=" + std::to_string(distance) +
                              " output=" + std::to_string(output.size()) + " length=" + std::to_string(length));
                for (unsigned i = 0; i < length; ++i) output.push_back(output[output.size() - distance]);
            }
        }
    }
    if (output.size() != expected_size) zip_error("DEFLATE size differs from central directory");
    return output;
}

struct Entry {
    std::uint16_t flags = 0, method = 0;
    std::uint32_t crc = 0, compressed = 0, uncompressed = 0, local_offset = 0;
    std::string name;
    bool directory = false;
};

Bytes read_archive(const fs::path& path, const ZipLimits& limits) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) zip_error("cannot open archive");
    const auto end_position = in.tellg();
    if (end_position == std::streampos(-1)) zip_error("cannot determine archive size");
    const auto size = static_cast<std::uint64_t>(static_cast<std::streamoff>(end_position));
    if (size < 22 || size > limits.max_archive_bytes) zip_error("archive size out of range");
    Bytes bytes(static_cast<std::size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) zip_error("cannot read archive");
    return bytes;
}

struct CentralDirectory {
    std::size_t offset = 0, end = 0;
    unsigned count = 0;
};

CentralDirectory central_directory(const Bytes& bytes, const ZipLimits& limits) {
    if (bytes.size() < 22) zip_error("missing end record");
    const std::size_t floor = bytes.size() > 65557 ? bytes.size() - 65557 : 0;
    std::size_t eocd = std::string::npos;
    for (std::size_t i = bytes.size() - 22;; --i) {
        if (le32(bytes, i) == 0x06054b50 && i + 22 + le16(bytes, i + 20) == bytes.size()) { eocd = i; break; }
        if (i == floor) break;
    }
    if (eocd == std::string::npos) zip_error("missing end-of-central-directory record");
    if (le16(bytes, eocd + 4) || le16(bytes, eocd + 6)) zip_error("multi-disk archives are not supported");
    const auto count = le16(bytes, eocd + 10);
    const auto size = le32(bytes, eocd + 12);
    const auto offset = le32(bytes, eocd + 16);
    if (count == 0xffff || size == 0xffffffffu || offset == 0xffffffffu) zip_error("ZIP64 is not supported");
    if (!count || count > limits.max_files) zip_error("file count out of range");
    if (offset > eocd || size > eocd - offset || offset + size != eocd) zip_error("invalid central directory range");
    return {offset, offset + size, count};
}

std::vector<Entry> parse_entries(const Bytes& bytes, const CentralDirectory& central, const ZipLimits& limits) {
    std::vector<Entry> entries;
    std::set<std::string> names;
    std::uint64_t total = 0;
    const auto count = central.count;
    const auto end = central.end;
    std::size_t pos = central.offset;
    for (unsigned index = 0; index < count; ++index) {
        if (pos > end || end - pos < 46 || le32(bytes, pos) != 0x02014b50) zip_error("invalid central directory entry");
        Entry entry;
        entry.flags = le16(bytes, pos + 8);
        entry.method = le16(bytes, pos + 10);
        entry.crc = le32(bytes, pos + 16);
        entry.compressed = le32(bytes, pos + 20);
        entry.uncompressed = le32(bytes, pos + 24);
        const auto name_length = le16(bytes, pos + 28), extra_length = le16(bytes, pos + 30);
        const auto comment_length = le16(bytes, pos + 32), disk = le16(bytes, pos + 34);
        const auto version = le16(bytes, pos + 4);
        const auto external = le32(bytes, pos + 38);
        entry.local_offset = le32(bytes, pos + 42);
        const std::size_t length = 46 + name_length + extra_length + comment_length;
        if (disk || length > end - pos) zip_error("invalid central directory entry bounds");
        if (entry.flags & 1) zip_error("encrypted entries are not supported");
        if (entry.method != 0 && entry.method != 8) zip_error("unsupported ZIP compression method");
        if ((version >> 8) == 3) {
            const auto mode = external >> 16;
            const auto type = mode & 0170000;
            if (type == 0120000) zip_error("symbolic links are not supported");
            if (type && type != 0100000 && type != 0040000) zip_error("special files are not supported");
        }
        entry.name = normalized_path(std::string(reinterpret_cast<const char*>(bytes.data() + pos + 46), name_length),
                                     entry.directory);
        auto key = detail::to_lower_ascii(entry.name);
        if (!names.insert(key).second) zip_error("duplicate entry path");
        if (!entry.directory) {
            total += entry.uncompressed;
            if (total > limits.max_total_bytes) zip_error("uncompressed size exceeds limit");
        }
        entries.push_back(std::move(entry));
        pos += length;
    }
    if (pos != end) zip_error("central directory size mismatch");
    return entries;
}

void extract_entries(const Bytes& bytes, const std::vector<Entry>& entries, const fs::path& destination) {
    std::error_code ec;
    bool empty = true;
    for (fs::directory_iterator it(destination, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) empty = false;
    if (ec || !empty) zip_error("destination must be an existing empty directory");
    try {
        for (const auto& entry : entries) {
            const auto target = destination / fs::u8path(entry.name);
            if (entry.directory) {
                fs::create_directories(target, ec);
                if (ec) zip_error("cannot create directory: " + ec.message());
                continue;
            }
            if (entry.local_offset > bytes.size() || bytes.size() - entry.local_offset < 30 ||
                le32(bytes, entry.local_offset) != 0x04034b50)
                zip_error("invalid local file header");
            const auto name_length = le16(bytes, entry.local_offset + 26);
            const auto extra_length = le16(bytes, entry.local_offset + 28);
            const std::size_t header = 30 + name_length + extra_length;
            if (entry.local_offset > bytes.size() || header > bytes.size() - entry.local_offset)
                zip_error("invalid local file header bounds");
            const std::size_t data = entry.local_offset + header;
            if (entry.compressed > bytes.size() - data) zip_error("truncated entry data");
            auto local_name = std::string(reinterpret_cast<const char*>(bytes.data() + entry.local_offset + 30),
                                          name_length);
            std::replace(local_name.begin(), local_name.end(), '\\', '/');
            if (entry.directory && !local_name.empty() && local_name.back() == '/') local_name.pop_back();
            if (local_name != entry.name) zip_error("local and central filenames differ");
            Bytes plain;
            if (entry.method == 0) {
                if (entry.compressed != entry.uncompressed) zip_error("stored entry size mismatch");
                plain.assign(bytes.begin() + static_cast<std::ptrdiff_t>(data),
                             bytes.begin() + static_cast<std::ptrdiff_t>(data + entry.compressed));
            } else {
                const Bytes compressed(bytes.begin() + static_cast<std::ptrdiff_t>(data),
                                       bytes.begin() + static_cast<std::ptrdiff_t>(data + entry.compressed));
                plain = inflate(compressed, entry.uncompressed);
            }
            if (crc32(plain) != entry.crc) zip_error("CRC-32 mismatch");
            fs::create_directories(target.parent_path(), ec);
            if (ec) zip_error("cannot create parent directory: " + ec.message());
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(plain.size()));
            out.close();
            if (!out) zip_error("cannot write extracted file");
        }
    } catch (...) {
        for (fs::directory_iterator it(destination, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            fs::remove_all(it->path(), ec);
        throw;
    }
}

class TemporaryDirectory {
public:
    fs::path path;
    TemporaryDirectory() {
        static std::atomic<unsigned> sequence{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code ec;
        const auto root = fs::temp_directory_path(ec);
        if (ec) throw std::runtime_error("cannot locate temporary directory: " + ec.message());
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            path = root / ("apmod-zip-" + std::to_string(stamp) + "-" + std::to_string(++sequence));
            if (fs::create_directory(path, ec)) return;
            if (ec) throw std::runtime_error("cannot create temporary directory: " + ec.message());
        }
        throw std::runtime_error("cannot allocate a unique temporary directory");
    }
    ~TemporaryDirectory() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
};

} // namespace

Status extract_zip_archive(const fs::path& archive, const fs::path& destination, ZipLimits limits) try {
    const auto bytes = read_archive(archive, limits);
    const auto central = central_directory(bytes, limits);
    const auto entries = parse_entries(bytes, central, limits);
    extract_entries(bytes, entries, destination);
    return {true, {}};
} catch (const std::exception& error) {
    return {false, error.what()};
}

Result<std::string> install_mod_zip(const fs::path& mods_dir, const fs::path& archive) try {
    std::error_code ec;
    const auto root = detail::existing_path(mods_dir, ec);
    if (ec || !fs::is_directory(root, ec)) return {false, {}, "invalid mods_dir: " + mods_dir.u8string()};
    if (detail::is_link(archive, ec) || ec || !fs::is_regular_file(archive, ec))
        return {false, {}, "invalid or linked ZIP archive: " + archive.u8string()};
    TemporaryDirectory temporary;
    const auto payload = temporary.path / "payload";
    if (!fs::create_directory(payload, ec)) return {false, {}, "cannot create extraction directory"};
    auto extracted = extract_zip_archive(archive, payload);
    if (!extracted.ok) return {false, {}, extracted.message};

    std::vector<fs::path> roots;
    bool loose_file = false;
    for (fs::directory_iterator it(payload, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        if (name == "__MACOSX" || (!name.empty() && name.front() == '.')) continue;
        if (it->is_directory(ec)) roots.push_back(it->path());
        else loose_file = true;
    }
    if (ec) return {false, {}, "cannot inspect extracted archive: " + ec.message()};
    auto source = roots.size() == 1 && !loose_file ? roots.front() : payload;
    if (source == payload) {
        const auto name = strip_disabled_prefix(archive.stem().u8string());
        if (!name.empty() && name != "payload") {
            const auto renamed = temporary.path / fs::u8path(name);
            fs::rename(source, renamed, ec);
            if (ec) return {false, {}, "cannot name extracted package: " + ec.message()};
            source = renamed;
        }
    }
    const auto name = strip_disabled_prefix(source.filename().u8string());
    auto installed = install_mod(root, source);
    if (!installed.ok) return {false, {}, installed.message};
    return {true, name, {}};
} catch (const std::exception& error) {
    return {false, {}, error.what()};
}

} // namespace apmod
