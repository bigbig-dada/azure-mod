#include "apmod/character.hpp"
#include "text_util.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <set>
#include <string_view>
#include <utility>

namespace apmod {
namespace {

using Bytes = std::vector<std::uint8_t>;
using View = std::string_view;
using Vec3 = std::array<double, 3>;

// Bound decoded buffers as well as source data: OBJ corners can expand into vertices.
constexpr std::size_t max_vertices = 1'000'000;
constexpr std::size_t max_indices = 6'000'000;
constexpr std::size_t max_obj_bytes = 64 * 1024 * 1024;

Vec3 face_normal(const MeshVertex& a, const MeshVertex& b, const MeshVertex& c) {
    Vec3 u, v;
    for (int i = 0; i < 3; ++i) {
        u[i] = double(b.position[i]) - a.position[i];
        v[i] = double(c.position[i]) - a.position[i];
    }
    return {u[1]*v[2] - u[2]*v[1], u[2]*v[0] - u[0]*v[2], u[0]*v[1] - u[1]*v[0]};
}

template <typename Vector>
bool normalize(const Vector& n, float* out) {
    const double x = n[0], y = n[1], z = n[2];
    const double length = std::sqrt(x*x + y*y + z*z);
    if (!(length > 0) || !std::isfinite(length)) return false;
    for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(n[i] / length);
    return true;
}

std::uint32_t le32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

float le_float(const std::uint8_t* p) {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    const auto bits = le32(p);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// Standalone preview buffers, not a game asset format.
std::string read_buffers(const Bytes& vb, const Bytes& ib, CharacterModel& model) {
    constexpr std::size_t stride = 8 * sizeof(float);
    if (vb.empty() || vb.size() % stride) return "expected nonempty .vb with 32-byte vertices";
    if (ib.empty() || ib.size() % 12) return "expected nonempty .ib with uint32 triangle triples";
    if (vb.size() / stride > max_vertices || ib.size() / 4 > max_indices)
        return ".vb or .ib too large for preview";

    const auto* p = vb.data();
    const auto read = [&p](auto& fields) {
        for (float& f : fields) {
            f = le_float(p);
            p += 4;
            if (!std::isfinite(f)) return false;
        }
        return true;
    };
    model.vertices.resize(vb.size() / stride);
    for (auto& v : model.vertices) {
        if (!read(v.position) || !read(v.normal) || !read(v.uv)) return "non-finite .vb vertex";
        if (!normalize(v.normal, v.normal)) return "zero .vb normal";
    }
    model.indices.reserve(ib.size() / 4);
    for (std::size_t i = 0; i < ib.size(); i += 4) {
        const auto index = le32(ib.data() + i);
        if (index >= model.vertices.size()) return ".ib index out of range";
        model.indices.push_back(index);
    }
    return {};
}

// Custom .skin: APS1, little-endian u32 counts, <i4f> bones, <8B> per .vb vertex.
std::string read_skin(const Bytes& bytes, CharacterModel& model) {
    static_assert(sizeof(SkinWeights) == 8);
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "APS1", 4) != 0)
        return "invalid .skin APS1 header";
    const auto count = le32(bytes.data() + 4);
    const auto vertices = le32(bytes.data() + 8);
    if (!count || count > max_bones) return "invalid .skin bone count";
    if (vertices != model.vertices.size()) return ".skin vertex count differs from .vb";
    if (bytes.size() != 12 + count * 20 + vertices * sizeof(SkinWeights))
        return "incorrect .skin size";

    const auto* p = bytes.data() + 12;
    model.bones.resize(count);
    for (std::size_t i = 0; i < count; ++i, p += 20) {
        const auto parent = le32(p);
        if (parent != UINT32_MAX && parent >= i) return "invalid .skin parent index";
        auto& bone = model.bones[i];
        bone.parent = parent == UINT32_MAX ? -1 : static_cast<std::int32_t>(parent);
        for (int j = 0; j < 3; ++j) bone.pivot[j] = le_float(p + 4 + j * 4);
        bone.angle = le_float(p + 16);
        if (!std::isfinite(bone.angle) || std::abs(bone.angle) > 3.14159265f)
            return "invalid .skin angle";
    }
    model.skin.resize(vertices);
    std::memcpy(model.skin.data(), p, vertices * sizeof(SkinWeights));
    for (const auto& skin : model.skin) {
        for (auto joint : skin.joints)
            if (joint >= count) return ".skin joint index out of range";
        int sum = 0;
        for (auto weight : skin.weights) sum += weight;
        if (sum != 255) return ".skin weights must sum to 255";
    }
    return {};
}

View take(View& text, char delimiter) {
    const auto part = text.substr(0, text.find(delimiter));
    text.remove_prefix(part.size());
    if (!text.empty()) text.remove_prefix(1);
    return part;
}

View word(View& line) {
    constexpr auto spaces = " \t\r";
    line.remove_prefix(std::min(line.size(), line.find_first_not_of(spaces)));
    const auto token = line.substr(0, line.find_first_of(spaces));
    line.remove_prefix(token.size());
    return token;
}

template <typename T>
bool number(View token, T& value) {
    if (!token.empty() && token.front() == '+') {
        token.remove_prefix(1);
        if (!token.empty() && token.front() == '-') return false;
    }
    if (token.empty()) return false;
    const auto end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

template <std::size_t N>
using Attributes = std::vector<std::array<float, N>>;

template <std::size_t N>
bool read_attribute(View line, Attributes<N>& values) {
    auto& item = values.emplace_back();
    for (auto& f : item) {
        if (!number(word(line), f) || !std::isfinite(f)) return false;
    }
    return word(line).empty();
}

template <std::size_t N>
bool lookup(View token, const Attributes<N>& values, float (&out)[N]) {
    int index;
    if (!number(token, index)) return false;
    if (index < 0) index += static_cast<int>(values.size()) + 1;
    if (index <= 0 || static_cast<std::size_t>(index) > values.size()) return false;
    const auto& value = values[index - 1];
    std::copy(value.begin(), value.end(), out);
    return true;
}

bool prepare_face(MeshVertex (&face)[4], std::size_t count, bool has_normals) {
    for (int diagonal = 0; diagonal < 2; ++diagonal) {
        auto n = face_normal(face[0], face[1], face[2]);
        if (count == 4) {
            const auto m = face_normal(face[0], face[2], face[3]);
            if (n[0]*m[0] + n[1]*m[1] + n[2]*m[2] <= 0) {
                // The first diagonal may be outside a concave quad.
                std::rotate(face, face + 1, face + 4);
                continue;
            }
            for (int i = 0; i < 3; ++i) n[i] += m[i];
        }
        if (has_normals) return n != Vec3{};
        if (!normalize(n, face[0].normal)) return false;
        for (std::size_t i = 1; i < count; ++i)
            std::copy_n(face[0].normal, 3, face[i].normal);
        return true;
    }
    return false;
}

std::string read_obj(const Bytes& bytes, CharacterModel& model) {
    if (bytes.empty()) return "empty OBJ";
    if (bytes.size() > max_obj_bytes) return "OBJ too large for preview";
    View text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (text.substr(0, 3) == "\xef\xbb\xbf") text.remove_prefix(3);
    Attributes<3> positions, normals;
    Attributes<2> uvs;
    View material;
    for (std::size_t row = 1; !text.empty(); ++row) {
        const auto error = [row](const std::string& message) {
            return "OBJ line " + std::to_string(row) + ": " + message;
        };
        auto line = take(text, '\n');
        if (line.size() > 4096) return error("line too long");
        if (line.find('\0') != View::npos) return error("unexpected NUL byte");
        line = line.substr(0, line.find('#'));
        const auto tag = word(line);
        // Exporter metadata only. Never open an MTL file or resolve texture paths.
        if (tag.empty() || tag == "o" || tag == "g" || tag == "s" || tag == "mtllib") continue;
        if (tag == "usemtl") {
            const auto name = word(line);
            if (name.empty() || !word(line).empty()) return error("expected one material name");
            if (name != material && (!material.empty() || !model.indices.empty()))
                return error("multiple materials not supported");
            material = name;
        } else if (tag == "v" || tag == "vn") {
            auto& values = tag == "v" ? positions : normals;
            if (values.size() >= max_vertices) return error("too many positions or normals");
            if (!read_attribute(line, values)) return error("expected three finite v/vn components");
            if (tag == "vn" && !normalize(values.back(), values.back().data()))
                return error("zero normal");
        } else if (tag == "vt") {
            if (uvs.size() >= max_vertices) return error("too many texture coordinates");
            if (!read_attribute(line, uvs)) return error("expected two finite vt components");
            uvs.back()[1] = 1.0f - uvs.back()[1];
        } else if (tag == "f") {
            MeshVertex face[4]{};
            std::size_t count = 0;
            bool has_normals = false;
            for (auto ref = word(line); !ref.empty(); ref = word(line)) {
                if (count == 4) return error("only triangles and quads supported");
                auto& v = face[count];
                if (ref.back() == '/') return error("incomplete v/vt[/vn] reference");
                if (!lookup(take(ref, '/'), positions, v.position)) return error("invalid position index");
                if (!lookup(take(ref, '/'), uvs, v.uv)) return error("missing or invalid UV index");
                const bool provided = !ref.empty();
                if (count && has_normals != provided) return error("inconsistent face normals");
                has_normals = provided;
                if (has_normals && !lookup(ref, normals, v.normal)) return error("invalid normal index");
                ++count;
            }
            if (count < 3) return error("expected a triangle or quad");
            if (model.vertices.size() + count > max_vertices) return error("too many face vertices");
            if (!prepare_face(face, count, has_normals))
                return error("degenerate face or invalid quad; triangulate before export");
            // Keep face corners independent across UV seams and flat-shaded faces.
            const auto base = static_cast<std::uint32_t>(model.vertices.size());
            model.vertices.insert(model.vertices.end(), face, face + count);
            model.indices.insert(model.indices.end(), {base, base + 1, base + 2});
            if (count == 4) model.indices.insert(model.indices.end(), {base, base + 2, base + 3});
        } else {
            return error("unsupported directive: " + std::string(tag));
        }
    }
    return model.indices.empty() ? "OBJ has no faces" : "";
}

template <typename Mesh>
bool has_area(const Mesh& model) {
    const auto& v = model.vertices;
    const auto& idx = model.indices;
    for (std::size_t i = 0; i < idx.size(); i += 3) {
        if (face_normal(v[idx[i]], v[idx[i + 1]], v[idx[i + 2]]) != Vec3{}) return true;
    }
    return false;
}

template <typename Mesh>
std::string fit_preview(Mesh& model) {
    constexpr auto degenerate = "no non-degenerate triangles in character mesh";
    // Rounding scaled positions to float can create or erase triangle area.
    if (!has_area(model)) return degenerate;
    Vec3 center;
    double extent = 0;
    for (int i = 0; i < 3; ++i) {
        double low = model.vertices.front().position[i], high = low;
        for (const auto& v : model.vertices) {
            low = std::min(low, double(v.position[i]));
            high = std::max(high, double(v.position[i]));
        }
        center[i] = (low + high) / 2;
        if (i == 1) extent = (high - low) / 2;
    }
    for (const auto& v : model.vertices) {
        const auto x = v.position[0] - center[0], z = v.position[2] - center[2];
        extent = std::max(extent, std::sqrt(x*x + z*z));
    }
    if (!extent) return degenerate;
    const auto scale = 0.86 / extent;
    const auto fit = [&](float value, int axis) { return (value - center[axis]) * scale; };
    for (auto& bone : model.bones) {
        for (int i = 0; i < 3; ++i) {
            const double pivot = fit(bone.pivot[i], i);
            // Unlike vertices, pivots can lie arbitrarily far outside the unit-scale mesh.
            if (!std::isfinite(pivot) || std::abs(pivot) > 1024) return "invalid .skin pivot";
            bone.pivot[i] = static_cast<float>(pivot);
        }
    }
    for (auto& v : model.vertices) {
        for (int i = 0; i < 3; ++i)
            v.position[i] = static_cast<float>(fit(v.position[i], i));
    }
    return has_area(model) ? "" : degenerate;
}

} // namespace

void build_palette(const std::vector<Bone>& bones, float pose, BonePalette& out) noexcept {
    constexpr BoneMatrix identity{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    pose = std::isfinite(pose) ? std::clamp(pose, -1.0f, 1.0f) : 0.0f;
    const auto count = std::min(bones.size(), max_bones);
    if (pose == 0) {
        std::fill_n(out.begin(), count, identity);
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& bone = bones[i];
        const auto parent = static_cast<std::size_t>(bone.parent);
        const auto& base = parent < i ? out[parent] : identity;
        out[i] = base;
        if (bone.angle == 0) continue;

        // base * [R, pivot - R*pivot]; rotations about Z leave the Z row unchanged.
        const float angle = pose * bone.angle;
        const float c = std::cos(angle), s = std::sin(angle);
        const float x = bone.pivot[0], y = bone.pivot[1];
        const float tx = (1 - c)*x + s*y, ty = (1 - c)*y - s*x;
        for (int r = 0; r < 2; ++r) {
            const auto& p = base.rows[r];
            auto& row = out[i].rows[r];
            row[0] = p[0]*c + p[1]*s;
            row[1] = p[1]*c - p[0]*s;
            row[3] = p[0]*tx + p[1]*ty + p[3];
        }
    }
}

Result<CharacterModel> prepare_character(const ResidentSet& resources, std::size_t slot) try {
    const auto* mod = resources.select(slot);
    if (!mod) return {false, {}, "character slot out of range"};
    const auto missing = resources.assets.size();
    auto dds = missing, vb = missing, ib = missing, obj = missing, skin = missing;
    for (const auto index : mod->assets) {
        if (index >= missing) return {false, {}, "resident asset index out of range"};
        const auto ext = detail::to_lower_ascii(resources.assets[index].path.extension().u8string());
        std::size_t* target;
        if (ext == ".dds") target = &dds;
        else if (ext == ".vb") target = &vb;
        else if (ext == ".ib") target = &ib;
        else if (ext == ".obj") target = &obj;
        else if (ext == ".skin") target = &skin;
        else continue;
        if (*target != missing) return {false, {}, "multiple " + ext + " assets"};
        *target = index;
    }
    if (skin != missing && (obj != missing || vb == missing || ib == missing))
        return {false, {}, ".skin requires .vb + .ib, not .obj"};
    if (dds == missing) return {false, {}, "missing DDS texture"};
    const auto& texture = resources.assets[dds];
    if (!texture.dds || !texture.dds->width || !texture.dds->height ||
        !texture.dds->dxgi_format || texture.dds->mips.empty())
        return {false, {}, "missing or invalid DDS layout"};
    for (const auto& mip : texture.dds->mips) {
        if (!mip.width || !mip.height || !mip.row_bytes || !mip.rows || mip.offset > texture.bytes.size() ||
            mip.rows > (texture.bytes.size() - mip.offset) / mip.row_bytes)
            return {false, {}, "invalid resident DDS mip data"};
    }
    if (obj != missing && (vb != missing || ib != missing))
        return {false, {}, "cannot mix .obj with .vb or .ib"};
    if (obj == missing) {
        if (vb == missing && ib == missing) return {false, {}, "missing .obj or .vb + .ib mesh"};
        if (vb == missing) return {false, {}, "missing .vb for .ib mesh"};
        if (ib == missing) return {false, {}, "missing .ib for .vb mesh"};
    }

    CharacterModel model;
    model.texture = dds;
    auto error = obj != missing ? read_obj(resources.assets[obj].bytes, model)
                                : read_buffers(resources.assets[vb].bytes, resources.assets[ib].bytes, model);
    if (error.empty() && skin != missing) error = read_skin(resources.assets[skin].bytes, model);
    if (error.empty()) error = fit_preview(model);
    if (!error.empty()) return {false, {}, std::move(error)};
    return {true, std::move(model), {}};
} catch (const std::bad_alloc&) {
    return {false, {}, "not enough memory to prepare character"};
} catch (const std::filesystem::filesystem_error& e) {
    return {false, {}, e.what()};
}

namespace {

std::string validate_texture(const ResidentSet& resources, std::size_t index) {
    if (index >= resources.assets.size()) return "resident asset index out of range";
    const auto& texture = resources.assets[index];
    if (!texture.dds || !texture.dds->width || !texture.dds->height ||
        !texture.dds->dxgi_format || texture.dds->mips.empty())
        return "missing or invalid DDS layout";
    for (const auto& mip : texture.dds->mips) {
        if (!mip.width || !mip.height || !mip.row_bytes || !mip.rows || mip.offset > texture.bytes.size() ||
            mip.rows > (texture.bytes.size() - mip.offset) / mip.row_bytes)
            return "invalid resident DDS mip data";
    }
    return {};
}

std::string fit_preview_parts(std::vector<CharacterPart>& parts) {
    constexpr auto degenerate = "no non-degenerate triangles in character mesh";
    if (parts.empty() || parts.size() > 64) return "invalid character part count";
    std::size_t vertices = 0, indices = 0;
    for (const auto& part : parts) {
        if (!has_area(part)) return degenerate;
        vertices += part.vertices.size();
        indices += part.indices.size();
    }
    if (vertices > max_vertices || indices > max_indices) return "combined character mesh too large for preview";
    Vec3 center{};
    double extent = 0;
    for (int axis = 0; axis < 3; ++axis) {
        double low = parts.front().vertices.front().position[axis];
        double high = low;
        for (const auto& part : parts) {
            for (const auto& vertex : part.vertices) {
                low = std::min(low, double(vertex.position[axis]));
                high = std::max(high, double(vertex.position[axis]));
            }
        }
        center[axis] = (low + high) / 2;
        if (axis == 1) extent = (high - low) / 2;
    }
    for (const auto& part : parts) {
        for (const auto& vertex : part.vertices) {
            const auto x = double(vertex.position[0]) - center[0];
            const auto z = double(vertex.position[2]) - center[2];
            extent = std::max(extent, std::sqrt(x*x + z*z));
        }
    }
    if (!extent) return degenerate;
    const auto scale = 0.86 / extent;
    const auto fit = [&](float value, int axis) { return (double(value) - center[axis]) * scale; };
    for (auto& part : parts) {
        for (auto& bone : part.bones) {
            for (int axis = 0; axis < 3; ++axis) {
                const auto pivot = fit(bone.pivot[axis], axis);
                if (!std::isfinite(pivot) || std::abs(pivot) > 1024) return "invalid .skin pivot";
                bone.pivot[axis] = static_cast<float>(pivot);
            }
        }
        for (auto& vertex : part.vertices) {
            for (int axis = 0; axis < 3; ++axis)
                vertex.position[axis] = static_cast<float>(fit(vertex.position[axis], axis));
        }
        if (!has_area(part)) return degenerate;
    }
    return {};
}

} // namespace

Result<CharacterModel> prepare_character_parts(const ResidentSet& resources, std::size_t slot) try {
    const auto* mod = resources.select(slot);
    if (!mod) return {false, {}, "character slot out of range"};
    std::vector<std::size_t> dds, obj, vb, ib, skin;
    for (const auto index : mod->assets) {
        if (index >= resources.assets.size()) return {false, {}, "resident asset index out of range"};
        const auto ext = detail::to_lower_ascii(resources.assets[index].path.extension().u8string());
        auto* target = ext == ".dds" ? &dds : ext == ".obj" ? &obj : ext == ".vb" ? &vb :
                       ext == ".ib" ? &ib : ext == ".skin" ? &skin : nullptr;
        if (target) target->push_back(index);
    }
    if ((obj.size() <= 1 && vb.empty() && ib.empty() && skin.empty() && dds.size() <= 1) ||
        (obj.empty() && vb.size() == 1 && ib.size() == 1 && skin.size() <= 1 && dds.size() == 1))
        return prepare_character(resources, slot);
    if (!obj.empty() && (!vb.empty() || !ib.empty() || !skin.empty()))
        return {false, {}, "cannot mix .obj with .vb, .ib or .skin"};
    if (!vb.empty() && vb.size() != ib.size())
        return {false, {}, "multi-part VB/IB meshes must have matching pairs"};
    if (dds.empty()) return {false, {}, "missing DDS texture"};
    if (vb.empty() && obj.empty()) return {false, {}, "missing .obj or .vb + .ib mesh"};

    const auto& meshes = vb.empty() ? obj : vb;
    if (meshes.empty() || meshes.size() > 64) return {false, {}, "invalid character part count"};
    std::set<std::string> stems;
    std::vector<std::string> names;
    for (const auto index : meshes) {
        auto name = detail::to_lower_ascii(resources.assets[index].path.stem().u8string());
        if (name.empty() || !stems.insert(name).second) return {false, {}, "duplicate or empty mesh part name"};
        names.push_back(std::move(name));
    }
    if (dds.size() != 1 && dds.size() != meshes.size())
        return {false, {}, "multi-part textures must be shared or match every mesh stem"};
    std::set<std::size_t> used_textures;
    std::set<std::size_t> used_skins;
    std::vector<CharacterPart> parts;
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        std::size_t texture = dds.front();
        if (dds.size() > 1) {
            const auto match = std::find_if(dds.begin(), dds.end(), [&](std::size_t index) {
                return detail::to_lower_ascii(resources.assets[index].path.stem().u8string()) == names[i];
            });
            if (match == dds.end()) return {false, {}, "missing texture for mesh part: " + names[i]};
            texture = *match;
        }
        used_textures.insert(texture);
        auto error = validate_texture(resources, texture);
        if (!error.empty()) return {false, {}, error};
        CharacterModel raw;
        raw.texture = texture;
        if (!obj.empty()) {
            error = read_obj(resources.assets[meshes[i]].bytes, raw);
        } else {
            const auto stem = names[i];
            const auto indices = std::find_if(ib.begin(), ib.end(), [&](std::size_t index) {
                return detail::to_lower_ascii(resources.assets[index].path.stem().u8string()) == stem;
            });
            if (indices == ib.end()) return {false, {}, "missing .ib for mesh part: " + stem};
            error = read_buffers(resources.assets[meshes[i]].bytes, resources.assets[*indices].bytes, raw);
            const auto weights = std::find_if(skin.begin(), skin.end(), [&](std::size_t index) {
                return detail::to_lower_ascii(resources.assets[index].path.stem().u8string()) == stem;
            });
            if (error.empty() && weights != skin.end()) {
                used_skins.insert(*weights);
                error = read_skin(resources.assets[*weights].bytes, raw);
            }
        }
        if (!error.empty()) return {false, {}, names[i] + ": " + error};
        parts.push_back({std::move(raw.vertices), std::move(raw.indices), texture,
                         std::move(raw.bones), std::move(raw.skin)});
    }
    if (used_textures.size() != dds.size()) return {false, {}, "unmatched texture in multi-part character"};
    if (used_skins.size() != skin.size()) return {false, {}, "unmatched skin in multi-part character"};
    auto error = fit_preview_parts(parts);
    if (!error.empty()) return {false, {}, std::move(error)};
    CharacterModel model;
    model.parts = std::move(parts);
    return {true, std::move(model), {}};
} catch (const std::bad_alloc&) {
    return {false, {}, "not enough memory to prepare character"};
} catch (const std::filesystem::filesystem_error& e) {
    return {false, {}, e.what()};
}

} // namespace apmod
