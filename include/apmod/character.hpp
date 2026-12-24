#pragma once

#include "apmod/resident.hpp"

#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace apmod {

// Standalone preview convention: Y up, +Z front, UV origin at top left.
struct MeshVertex {
    float position[3];
    float normal[3];
    float uv[2];
};

struct SkinWeights {
    std::uint8_t joints[4];
    std::uint8_t weights[4];
};

struct Bone {
    std::int32_t parent;
    float pivot[3]; // Absolute bind position in preview space.
    float angle;    // Signed radians about +Z at pose 1.
};

struct BoneMatrix {
    float rows[3][4]; // Row-major affine transform of column vector [x,y,z,1].
};

inline constexpr std::size_t max_bones = 64;
using BonePalette = std::array<BoneMatrix, max_bones>;

// Writes one matrix per bone in parent-first order.
void build_palette(const std::vector<Bone>& bones, float pose, BonePalette& out) noexcept;

struct CharacterPart {
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::size_t texture = 0; // Absolute index in ResidentSet::assets.
    std::vector<Bone> bones{};
    std::vector<SkinWeights> skin{};
};

struct CharacterModel {
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::size_t texture = 0; // Absolute index in ResidentSet::assets.
    std::vector<Bone> bones{};
    std::vector<SkinWeights> skin{};
    // Multi-part previews keep each submesh and its material texture together.
    // Single-part models use the fields above to preserve the original layout.
    std::vector<CharacterPart> parts{};

    bool rigged() const {
        if (parts.empty()) return !bones.empty();
        return std::any_of(parts.begin(), parts.end(), [](const auto& part) { return !part.bones.empty(); });
    }
    std::size_t vertex_count() const {
        if (parts.empty()) return vertices.size();
        std::size_t count = 0;
        for (const auto& part : parts) count += part.vertices.size();
        return count;
    }
    std::size_t index_count() const {
        if (parts.empty()) return indices.size();
        std::size_t count = 0;
        for (const auto& part : parts) count += part.indices.size();
        return count;
    }
};

Result<CharacterModel> prepare_character(const ResidentSet& resources, std::size_t slot);
Result<CharacterModel> prepare_character_parts(const ResidentSet& resources, std::size_t slot);

} // namespace apmod
