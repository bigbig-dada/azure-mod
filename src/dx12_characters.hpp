#pragma once

#include "dx12_skinner.hpp"
#include "apmod/character.hpp"

#include <cstddef>
#include <optional>
#include <vector>

namespace apmod {

struct SkinStats {
    std::uint64_t dispatches = 0;
    std::uint64_t reused = 0;
};

struct CharacterMemory {
    UINT64 default_bytes = 0, palette_bytes = 0, staging_bytes = 0;
    dx12::MemoryBudget budget{};
    UINT64 resident_bytes() const { return default_bytes + palette_bytes; }
    UINT64 peak_bytes() const { return resident_bytes() + staging_bytes; }
};

class Dx12Characters {
public:
    static constexpr std::size_t palette_count = 64;
    Dx12Characters(ID3D12Device* device, ID3D12CommandQueue* queue, const ResidentSet& resources,
                   const std::vector<CharacterModel>& models, UINT64 gpu_budget);
    const CharacterMemory& memory() const { return memory_; }
    std::size_t size() const { return slots_.size(); }
    std::size_t part_count(std::size_t slot) const { return slots_.at(slot).parts.size(); }
    bool rigged(std::size_t slot) const {
        const auto& parts = slots_.at(slot).parts;
        return std::any_of(parts.begin(), parts.end(), [](const auto& part) { return !part.bones.empty(); });
    }
    void draw(ID3D12GraphicsCommandList* list, std::size_t slot, float yaw_radians, float aspect,
               float pose, std::size_t page, float pitch_radians = 0, float zoom = 1);
    D3D12_VERTEX_BUFFER_VIEW pose_vertices(ID3D12GraphicsCommandList* list, std::size_t slot,
                                           float pose, std::size_t page);
    void pose_model(ID3D12GraphicsCommandList* list, std::size_t slot, float pose, std::size_t page);
    const SkinStats& stats() const { return stats_; }
    void reset_stats() { stats_ = {}; }

private:
    struct Buffers {
        dx12::Resource vertices, indices, texture, weights;
    };
    struct Part {
        Buffers buffers;
        D3D12_VERTEX_BUFFER_VIEW vertex_view;
        D3D12_INDEX_BUFFER_VIEW index_view;
        D3D12_GPU_DESCRIPTOR_HANDLE srv;
        UINT index_count;
        bool srgb;
        std::vector<Bone> bones;
        dx12::Resource skinned;
        float cached_pose = 0;
    };
    struct Slot {
        std::vector<Part> parts;
    };

    dx12::ComPtr<ID3D12RootSignature> root_;
    dx12::ComPtr<ID3D12PipelineState> pipeline_;
    dx12::ComPtr<ID3D12DescriptorHeap> heap_;
    std::vector<Slot> slots_;
    std::optional<Dx12Skinner> skinner_;
    dx12::Resource palettes_;
    void* mapped_ = nullptr;
    std::size_t palette_stride_ = 0;
    std::size_t palette_parts_ = 1;
    SkinStats stats_;
    CharacterMemory memory_;
    D3D12_VERTEX_BUFFER_VIEW pose_part(ID3D12GraphicsCommandList* list, std::size_t slot,
                                       std::size_t part, float pose, std::size_t page);
};

} // namespace apmod
