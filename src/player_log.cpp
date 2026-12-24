#include "apmod/player_log.hpp"
#include "text_util.hpp"

#include <fstream>
#include <limits>
#include <regex>

namespace apmod {

Result<Direct3DVersion> detect_direct3d(const std::filesystem::path& player_log) {
    std::ifstream in(player_log, std::ios::binary);
    if (!in) return {false, {}, "cannot open Unity player log: " + player_log.u8string()};

    Direct3DVersion version;
    bool expect_version = false;
    std::size_t line_no = 0;
    char buffer[512];
    while (in.getline(buffer, sizeof buffer) || in.gcount() > 0) {
        if (in.bad()) break;
        // getline counts the newline when present, but does not copy it into the buffer.
        const auto length = in.gcount() - (in.good() ? 1 : 0);
        const bool truncated = in.fail();
        if (truncated) {
            in.clear();
            in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
        }
        std::string line(buffer, static_cast<std::size_t>(length));
        if (++line_no == 1) detail::strip_utf8_bom(line);
        line = detail::trim(line);
        if (line.empty() && !truncated) continue;

        // A new startup or device attempt invalidates even a previously confirmed DX12 block.
        if (line.rfind("Initialize engine version:", 0) == 0 ||
            line.rfind("GfxDevice: creating device", 0) == 0 ||
            line == "Direct3D:" || line == "Vulkan:" || line == "OpenGL:") {
            version = {};
            expect_version = !truncated && line == "Direct3D:";
        } else if (expect_version) {
            expect_version = false;
            static const std::regex field(
                R"(Version:\s*Direct3D\s+(11|12)(?:\.\d+)?(?:\s+\[level\s+\d+(?:\.\d+)?\])?)");
            std::smatch match;
            if (!truncated && std::regex_match(line, match, field)) {
                version = {match[1] == "12" ? 12 : 11, line_no};
            }
        }
    }
    if (in.bad() || !in.eof()) return {false, {}, "cannot read Unity player log: " + player_log.u8string()};
    if (!version.major) {
        return {false, {}, "cannot confirm Direct3D version; check the latest Unity player log after graphics initialization"};
    }
    return {true, version, {}};
}

} // namespace apmod
