#include "apmod/dx12_probe.hpp"

#include "dx12_util.hpp"

#include <cstring>
#include <stdexcept>

namespace apmod {
namespace {

using dx12::check;
using Microsoft::WRL::ComPtr;

const ResidentAsset& first_dds(const ResidentSet& set, const PreparedMod& mod) {
    for (auto index : mod.assets) {
        if (index >= set.assets.size()) throw std::runtime_error("invalid asset index: " + mod.name);
        if (set.assets[index].dds) return set.assets[index];
    }
    throw std::runtime_error("no DDS in mod: " + mod.name);
}

ComPtr<ID3D12PipelineState> create_pipeline(ID3D12Device* device, ComPtr<ID3D12RootSignature>& root) {
    static constexpr char shader[] = R"(
        Texture2D<float4> image : register(t0);
        RWStructuredBuffer<uint> colors : register(u0);
        cbuffer Params : register(b0) { uint slot; };
        [numthreads(1, 1, 1)]
        void main() {
            uint4 c = (uint4)round(saturate(image.Load(int3(0, 0, 0))) * 255.0);
            colors[slot] = c.r | (c.g << 8) | (c.b << 16) | (c.a << 24);
        }
    )";
    auto code = dx12::compile_shader(shader, "main", "cs_5_0");

    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable = {1, &range};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[1].Descriptor = {0, 0};
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[2].Constants = {0, 0, 1};
    D3D12_ROOT_SIGNATURE_DESC desc{3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    root = dx12::create_root_signature(device, desc);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = root.Get();
    pso.CS = {code->GetBufferPointer(), code->GetBufferSize()};
    ComPtr<ID3D12PipelineState> pipeline;
    check(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&pipeline)), "CreateComputePipelineState");
    return pipeline;
}

} // namespace

Result<Dx12Report> probe_dx12(const ResidentSet& set, std::uint32_t iterations, bool warp) try {
    if (set.mods.size() != 2) return {false, {}, "DX12 probe requires exactly two mods"};
    if (iterations < 2 || iterations > 100000) return {false, {}, "DX12 iterations must be 2..100000"};
    const auto& first = first_dds(set, set.mods[0]);
    const auto& second = first_dds(set, set.mods[1]);

    Dx12Report report;
    auto device = dx12::create_device(warp, report.adapter);
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
    UINT64 frequency = 0;
    check(queue->GetTimestampFrequency(&frequency), "GetTimestampFrequency");
    if (!frequency) throw std::runtime_error("zero GPU timestamp frequency");
    ComPtr<ID3D12QueryHeap> queries;
    D3D12_QUERY_HEAP_DESC query_desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
    check(device->CreateQueryHeap(&query_desc, IID_PPV_ARGS(&queries)), "CreateQueryHeap");

    ComPtr<ID3D12RootSignature> root;
    auto pipeline = create_pipeline(device.Get(), root);
    ComPtr<ID3D12CommandAllocator> allocator;
    auto list = dx12::create_direct_list(device.Get(), allocator, pipeline.Get());

    auto heap = dx12::create_srv_heap(device.Get(), 2);
    const auto stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu = heap->GetCPUDescriptorHandleForHeapStart();
    auto gpu = heap->GetGPUDescriptorHandleForHeapStart();
    const D3D12_GPU_DESCRIPTOR_HANDLE handles[] = {gpu, {gpu.ptr + stride}};
    UINT64 staging_size = 0;
    const auto a = dx12::plan_texture(device.Get(), first, staging_size);
    const auto b = dx12::plan_texture(device.Get(), second, staging_size);
    UINT64 ticks[2];
    const auto color_bytes = iterations * sizeof(std::uint32_t);
    const auto textures = dx12::allocation_size(device.Get(), a.desc) + dx12::allocation_size(device.Get(), b.desc);
    dx12::memory_budget(device.Get()).require(
        textures + dx12::buffer_allocation_size(device.Get(), color_bytes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        dx12::buffer_allocation_size(device.Get(), staging_size, D3D12_RESOURCE_STATE_GENERIC_READ) +
        dx12::buffer_allocation_size(device.Get(), sizeof(ticks) + color_bytes, D3D12_RESOURCE_STATE_COPY_DEST));
    const dx12::UploadBuffer staging(device.Get(), staging_size);
    constexpr auto state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    auto first_texture = dx12::upload_texture(device.Get(), list.Get(), a, cpu, state, staging);
    cpu.ptr += stride;
    auto second_texture = dx12::upload_texture(device.Get(), list.Get(), b, cpu, state, staging);

    auto output = dx12::buffer(device.Get(), color_bytes, D3D12_HEAP_TYPE_DEFAULT,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    auto readback = dx12::buffer(device.Get(), sizeof(ticks) + color_bytes, D3D12_HEAP_TYPE_READBACK,
                                 D3D12_RESOURCE_STATE_COPY_DEST);
    list->SetDescriptorHeaps(1, heap.GetAddressOf());
    list->SetComputeRootSignature(root.Get());
    list->SetComputeRootUnorderedAccessView(1, output->GetGPUVirtualAddress());
    list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
    // Each dispatch writes a different slot, so the UAV needs no intervening barrier.
    for (UINT i = 0; i < iterations; ++i) {
        list->SetComputeRootDescriptorTable(0, handles[i & 1]);
        list->SetComputeRoot32BitConstant(2, i, 0);
        list->Dispatch(1, 1, 1);
    }
    list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
    dx12::transition(list.Get(), output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                     D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, readback.Get(), 0);
    list->CopyBufferRegion(readback.Get(), sizeof(ticks), output.Get(), 0, color_bytes);
    dx12::execute_and_wait(device.Get(), queue.Get(), list.Get());

    void* mapped = nullptr;
    check(readback->Map(0, nullptr, &mapped), "Map readback");
    std::memcpy(ticks, mapped, sizeof(ticks));
    const auto* data = static_cast<const std::uint8_t*>(mapped) + sizeof(ticks);
    const auto* colors = reinterpret_cast<const std::uint32_t*>(data);
    report.first_rgba = colors[0];
    report.second_rgba = colors[1];
    bool consistent = true;
    for (UINT i = 2; i < iterations; ++i) {
        if (colors[i] != colors[i & 1]) consistent = false;
    }
    D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
    if (!consistent) throw std::runtime_error("inconsistent alternating DDS samples");
    if (ticks[1] < ticks[0]) throw std::runtime_error("invalid GPU timestamps");
    report.gpu_ms = 1000.0 * static_cast<double>(ticks[1] - ticks[0]) / static_cast<double>(frequency);
    return {true, report, ""};
} catch (const std::exception& e) {
    return {false, {}, e.what()};
}

} // namespace apmod
