#pragma once

#include "dx12_util.hpp"

namespace apmod {

class Dx12Skinner {
public:
    explicit Dx12Skinner(ID3D12Device* device);

    // Caller owns barriers and lifetimes: three non-pixel SRVs and a separate UAV.
    // One 1D dispatch supports up to 65535 * 64 vertices; zero is a no-op.
    void dispatch(ID3D12GraphicsCommandList* list, UINT vertex_count,
                  D3D12_GPU_VIRTUAL_ADDRESS vertices, D3D12_GPU_VIRTUAL_ADDRESS weights,
                  D3D12_GPU_VIRTUAL_ADDRESS palette, D3D12_GPU_VIRTUAL_ADDRESS output) const;

private:
    dx12::ComPtr<ID3D12RootSignature> root_;
    dx12::ComPtr<ID3D12PipelineState> pipeline_;
};

} // namespace apmod
