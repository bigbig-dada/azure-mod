#pragma once

#include "dx12_skinner.hpp"
#include "apmod/character.hpp"

#include <array>
#include <cstddef>
#include <optional>

namespace apmod {

struct SkinStats {
    std::uint64_t dispatches = 0;
    std::uint64_t reused = 0;
};

class Dx12Characters {
public:
    static constexpr std::size_t palette_count = 64;
    Dx12Characters(ID3D12Device* device, ID3D12CommandQueue* queue, const ResidentSet& resources,
                   const std::array<CharacterModel, 2>& models);
    void draw(ID3D12GraphicsCommandList* list, std::size_t slot, float yaw_radians, float aspect,
              float pose, std::size_t page);
    D3D12_VERTEX_BUFFER_VIEW pose_vertices(ID3D12GraphicsCommandList* list, std::size_t slot,
                                           float pose, std::size_t page);
    const SkinStats& stats() const { return stats_; }

private:
    struct Buffers {
        dx12::Resource vertices, indices, texture, weights;
    };
    struct Slot {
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

    dx12::ComPtr<ID3D12RootSignature> root_;
    dx12::ComPtr<ID3D12PipelineState> pipeline_;
    dx12::ComPtr<ID3D12DescriptorHeap> heap_;
    std::array<Slot, 2> slots_{};
    std::optional<Dx12Skinner> skinner_;
    dx12::Resource palettes_;
    void* mapped_ = nullptr;
    std::size_t palette_stride_ = 0;
    SkinStats stats_;
};

} // namespace apmod
