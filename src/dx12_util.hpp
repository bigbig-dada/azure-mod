#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace apmod {
struct ResidentAsset;
}

namespace apmod::dx12 {

using Microsoft::WRL::ComPtr;
using Resource = ComPtr<ID3D12Resource>;

void check(HRESULT hr, const char* operation);
ComPtr<ID3D12Device> create_device(bool warp, std::string& name);
ComPtr<ID3DBlob> compile_shader(const char* source, const char* entry, const char* profile);
ComPtr<ID3D12RootSignature> create_root_signature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc);
ComPtr<ID3D12DescriptorHeap> create_srv_heap(ID3D12Device* device, UINT count);

Resource allocate(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc,
                  D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state);
Resource buffer(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state);
void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
// Keep staging alive until the copy has completed on the queue.
Resource upload_texture(ID3D12Device* device, ID3D12GraphicsCommandList* list, const ResidentAsset& asset,
                        D3D12_CPU_DESCRIPTOR_HANDLE srv, D3D12_RESOURCE_STATES state, Resource& staging);

ComPtr<ID3D12GraphicsCommandList> create_direct_list(ID3D12Device* device,
    ComPtr<ID3D12CommandAllocator>& allocator, ID3D12PipelineState* initial_state);
void execute_and_wait(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12GraphicsCommandList* list);

} // namespace apmod::dx12
