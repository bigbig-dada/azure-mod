#include "snapshot_io.hpp"
#include "mod_files.hpp"
#include "mod_rename.hpp"

#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace fs = std::filesystem;

namespace apmod::detail {
namespace {

constexpr std::size_t kMaxSnapshotBytes = 64 * 1024 * 1024;

struct Digest {
#ifdef _WIN32
    BCRYPT_ALG_HANDLE provider = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    ~Digest() {
        if (hash) BCryptDestroyHash(hash);
        if (provider) BCryptCloseAlgorithmProvider(provider, 0);
    }
    bool init() {
        return BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
               BCryptCreateHash(provider, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    bool update(unsigned char* bytes, std::size_t count) {
        return BCryptHashData(hash, bytes, static_cast<ULONG>(count), 0) >= 0;
    }
    bool finish(unsigned char* bytes) { return BCryptFinishHash(hash, bytes, 32, 0) >= 0; }
#else
    EVP_MD_CTX* hash = EVP_MD_CTX_new();
    ~Digest() { EVP_MD_CTX_free(hash); }
    bool init() { return hash && EVP_DigestInit_ex(hash, EVP_sha256(), nullptr) == 1; }
    bool update(unsigned char* bytes, std::size_t count) { return EVP_DigestUpdate(hash, bytes, count) == 1; }
    bool finish(unsigned char* bytes) { return EVP_DigestFinal_ex(hash, bytes, nullptr) == 1; }
#endif
};

} // namespace

std::string sha256(std::istream& in, const std::atomic_bool* stop) {
    Digest digest;
    if (!digest.init()) return {};
    unsigned char buffer[65536];
    while (in) {
        if (stop && *stop) return {};
        in.read(reinterpret_cast<char*>(buffer), sizeof(buffer));
        if (in.gcount() && !digest.update(buffer, static_cast<std::size_t>(in.gcount()))) return {};
    }
    unsigned char bytes[32];
    if (in.bad() || !in.eof() || !digest.finish(bytes)) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

Status write_snapshot(const fs::path& mods_dir, const fs::path& file,
                      const std::string& tag, const std::string& contents) {
    if (contents.size() > kMaxSnapshotBytes) return {false, "snapshot exceeds 64 MiB"};
    std::error_code ec;
    const auto root = existing_path(mods_dir, ec);
    if (ec) return {false, "invalid mods_dir: " + mods_dir.u8string()};
    const auto parent = existing_path(file.has_parent_path() ? file.parent_path() : fs::path("."), ec);
    if (ec || !fs::is_directory(parent, ec) || !file.has_filename())
        return {false, "invalid output path: " + file.u8string()};
    auto rel = parent.lexically_relative(root);
    if (!rel.empty() && *rel.begin() != "..") return {false, "save snapshots outside mods_dir"};
    const auto dest = parent / file.filename();
    auto available = check_available(dest);
    if (!available.ok) return available;
    std::istringstream payload(contents);
    const auto checksum = sha256(payload);
    if (checksum.empty()) return {false, "cannot checksum snapshot"};
    auto stage = dest;
    stage += ".lock";
    if (!fs::create_directory(stage, ec)) return {false, "cannot create staging directory: " + stage.u8string()};
    const auto temp = stage / "snapshot";
    std::ofstream out(temp, std::ios::binary);
    out << tag << '\t' << checksum << '\n' << contents;
    out.close();
    Status status = out ? rename_new(temp, dest) : Status{false, "cannot write snapshot: " + dest.u8string()};
    if (!status.ok) fs::remove(temp, ec);
    fs::remove(stage, ec);
    return status;
}

Result<std::string> read_snapshot(const fs::path& file, const std::string& tag, std::string* checksum) {
    std::error_code ec;
    if (is_link(file, ec) || ec || !fs::is_regular_file(file, ec))
        return {false, {}, "invalid snapshot file: " + file.u8string()};
    const auto size = fs::file_size(file, ec);
    const auto header_size = tag.size() + 66;
    if (ec || size < header_size || size - header_size > kMaxSnapshotBytes)
        return {false, {}, "invalid snapshot size"};
    std::ifstream in(file, std::ios::binary);
    std::string header(header_size, '\0');
    std::string body(static_cast<std::size_t>(size - header_size), '\0');
    if (!in.read(header.data(), static_cast<std::streamsize>(header.size())) ||
        header.compare(0, tag.size() + 1, tag + "\t") != 0 || header.back() != '\n' ||
        !in.read(body.data(), static_cast<std::streamsize>(body.size())) || in.peek() != EOF || in.bad())
        return {false, {}, "invalid or incomplete snapshot: " + file.u8string()};
    std::istringstream payload(body);
    auto digest = sha256(payload);
    if (digest != header.substr(tag.size() + 1, 64)) return {false, {}, "snapshot checksum mismatch"};
    if (checksum) *checksum = std::move(digest);
    return {true, std::move(body), {}};
}

} // namespace apmod::detail
