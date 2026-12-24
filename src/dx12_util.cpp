#include "dx12_util.hpp"

#include "apmod/resident.hpp"

#include <d3dcompiler.h>
#include <dxgi1_4.h>

#include <cstring>
#include <sstream>
#include <stdexcept>

namespace apmod::dx12 {

void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        std::ostringstream message;
        message << operation << " failed (HRESULT 0x" << std::hex << static_cast<unsigned long>(hr) << ')';
        throw std::runtime_error(message.str());
    }
}

ComPtr<ID3D12Device> create_device(bool warp, std::string& name) {
    ComPtr<IDXGIFactory4> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        HRESULT hr = warp ? factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))
                          : factory->EnumAdapters1(i, &adapter);
        if (!warp && hr == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("no D3D12 hardware adapter");
        check(hr, warp ? "EnumWarpAdapter" : "EnumAdapters1");
        DXGI_ADAPTER_DESC1 desc{};
        check(adapter->GetDesc1(&desc), "GetDesc1");
        if (!warp && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;

        ComPtr<ID3D12Device> device;
        hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
        if (!warp && hr == DXGI_ERROR_UNSUPPORTED) continue;
        check(hr, "D3D12CreateDevice");
        char utf8[512];
        if (!WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8), nullptr, nullptr)) {
            throw std::runtime_error("cannot convert adapter name to UTF-8");
        }
        name = utf8;
        return device;
    }
}

ComPtr<ID3DBlob> compile_shader(const char* source, const char* entry, const char* profile) {
    ComPtr<ID3DBlob> code, errors;
    HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, profile,
                            0, 0, &code, &errors);
    check(hr, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "D3DCompile");
    return code;
}

ComPtr<ID3D12RootSignature> create_root_signature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc) {
    ComPtr<ID3DBlob> signature, errors;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors);
    check(hr, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "D3D12SerializeRootSignature");
    ComPtr<ID3D12RootSignature> root;
    check(device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                      IID_PPV_ARGS(&root)), "CreateRootSignature");
    return root;
}

ComPtr<ID3D12DescriptorHeap> create_srv_heap(ID3D12Device* device, UINT count) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, count,
                                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    ComPtr<ID3D12DescriptorHeap> heap;
    check(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap");
    return heap;
}

MemoryBudget memory_budget(ID3D12Device* device) {
    D3D12_FEATURE_DATA_ARCHITECTURE arch{};
    check(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch, sizeof(arch)), "Query GPU architecture");
    ComPtr<IDXGIFactory4> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
    ComPtr<IDXGIAdapter3> adapter;
    check(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter)), "EnumAdapterByLuid");
    auto available = [&](DXGI_MEMORY_SEGMENT_GROUP group) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        check(adapter->QueryVideoMemoryInfo(0, group, &info), "QueryVideoMemoryInfo");
        return info.Budget > info.CurrentUsage ? info.Budget - info.CurrentUsage : UINT64{0};
    };
    return {arch.UMA != FALSE, available(DXGI_MEMORY_SEGMENT_GROUP_LOCAL),
            arch.UMA ? 0 : available(DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL)};
}

void MemoryBudget::require(UINT64 default_bytes, UINT64 transfer_bytes, UINT64 peak_limit) const {
    auto verify = [](const char* scope, UINT64 required, UINT64 available) {
        if (required > available) {
            throw std::runtime_error(std::string("GPU budget exceeded (") + scope + "): required=" +
                                     std::to_string(required) + " available=" + std::to_string(available) + " bytes");
        }
    };
    if (transfer_bytes > UINT64_MAX - default_bytes) throw std::runtime_error("GPU allocation size overflow");
    const auto peak = default_bytes + transfer_bytes;
    verify("combined peak", peak, peak_limit);
    // UPLOAD and READBACK share the local segment with DEFAULT on UMA devices only.
    verify("DXGI local", uma ? peak : default_bytes, local_available);
    if (!uma) verify("DXGI non-local", transfer_bytes, nonlocal_available);
}

UINT64 allocation_size(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc) {
    const auto bytes = device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    if (!bytes || bytes == UINT64_MAX) throw std::runtime_error("invalid GPU resource allocation size");
    return bytes;
}

Resource allocate(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc,
                  D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    Resource resource;
    check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                          IID_PPV_ARGS(&resource)), "CreateCommittedResource");
    return resource;
}

static D3D12_RESOURCE_DESC buffer_desc(UINT64 size, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    return desc;
}

UINT64 buffer_allocation_size(ID3D12Device* device, UINT64 size, D3D12_RESOURCE_STATES state) {
    return allocation_size(device, buffer_desc(size, state));
}

Resource buffer(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    return allocate(device, buffer_desc(size, state), type, state);
}

UploadBuffer::UploadBuffer(ID3D12Device* device, UINT64 size)
    : resource(buffer(device, size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ)) {
    D3D12_RANGE no_read{};
    void* data = nullptr;
    check(resource->Map(0, &no_read, &data), "Map upload");
    mapped = static_cast<std::uint8_t*>(data);
}

void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, 0, before, after};
    list->ResourceBarrier(1, &barrier);
}

TextureUpload plan_texture(ID3D12Device* device, const ResidentAsset& asset, UINT64& staging_size) {
    if (!asset.dds || asset.dds->mips.empty()) throw std::runtime_error("DDS has no mip 0");
    const auto& dds = *asset.dds;
    const auto& mip = dds.mips.front();
    TextureUpload texture{};
    auto& desc = texture.desc;
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = dds.width;
    desc.Height = dds.height;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = static_cast<DXGI_FORMAT>(dds.dxgi_format);

    UINT64 size = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &texture.layout, &texture.rows, &texture.row_bytes, &size);
    if (size == UINT64_MAX || !texture.rows || !texture.row_bytes || mip.width != dds.width || mip.height != dds.height ||
        texture.rows != mip.rows || texture.row_bytes != mip.row_bytes || mip.offset > asset.bytes.size() ||
        mip.rows > (asset.bytes.size() - mip.offset) / mip.row_bytes) {
        throw std::runtime_error("invalid DDS mip 0 layout or byte count");
    }
    constexpr UINT64 mask = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1;
    texture.layout.Offset = (staging_size + mask) & ~mask;
    staging_size = texture.layout.Offset + size;
    texture.source = asset.bytes.data() + mip.offset;
    return texture;
}

Resource upload_texture(ID3D12Device* device, ID3D12GraphicsCommandList* list, const TextureUpload& texture,
                        D3D12_CPU_DESCRIPTOR_HANDLE srv, D3D12_RESOURCE_STATES state, const UploadBuffer& staging) {
    auto image = allocate(device, texture.desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    auto* dst = staging.mapped + texture.layout.Offset;
    for (std::size_t row = 0; row < texture.rows; ++row) {
        std::memcpy(dst + row * texture.layout.Footprint.RowPitch,
                    texture.source + row * texture.row_bytes, texture.row_bytes);
    }

    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = staging.resource.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint = texture.layout;
    to.pResource = image.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    transition(list, image.Get(), D3D12_RESOURCE_STATE_COPY_DEST, state);
    device->CreateShaderResourceView(image.Get(), nullptr, srv);
    return image;
}

ComPtr<ID3D12GraphicsCommandList> create_direct_list(ID3D12Device* device,
    ComPtr<ID3D12CommandAllocator>& allocator, ID3D12PipelineState* initial_state) {
    constexpr auto type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12GraphicsCommandList> list;
    check(device->CreateCommandAllocator(type, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
    check(device->CreateCommandList(0, type, allocator.Get(), initial_state,
                                    IID_PPV_ARGS(&list)), "CreateCommandList");
    return list;
}

void execute_and_wait(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12GraphicsCommandList* list) {
    check(list->Close(), "Close command list");
    ComPtr<ID3D12Fence> fence;
    check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    ID3D12CommandList* batch[] = {list};
    queue->ExecuteCommandLists(1, batch);
    check(queue->Signal(fence.Get(), 1), "Signal");
    // A null event requests a synchronous wait, once for the entire submission.
    check(fence->SetEventOnCompletion(1, nullptr), "SetEventOnCompletion");
    check(device->GetDeviceRemovedReason(), "D3D12 device");
    if (fence->GetCompletedValue() != 1) throw std::runtime_error("GPU fence did not complete");
}

} // namespace apmod::dx12
