#include "apmod/character.hpp"
#include "dx12_skinner.hpp"

#include <cmath>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

using namespace apmod;

static dx12::Resource upload(ID3D12Device* device, const void* data, std::size_t bytes) {
    auto resource = dx12::buffer(device, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped = nullptr;
    D3D12_RANGE no_read{};
    dx12::check(resource->Map(0, &no_read, &mapped), "Map upload");
    std::memcpy(mapped, data, bytes);
    resource->Unmap(0, nullptr);
    return resource;
}

int main() try {
    static_assert(sizeof(MeshVertex) == 32 && sizeof(SkinWeights) == 8 && sizeof(BoneMatrix) == 48);
    constexpr float s = 0.8660254f;
    const BoneMatrix palette[] = {
        {{{1, 0, 0, 3}, {0, 1, 0, -2}, {0, 0, 1, 1}}},
        {{{0, -1, 0, 1}, {1, 0, 0, 2}, {0, 0, 1, 3}}},
        {{{1, 0, 0, -1}, {0, 0, -1, -2}, {0, 1, 0, -3}}},
        {{{0, 0, 1, 4}, {0, 1, 0, -1}, {-1, 0, 0, 0}}},
        {{{-0.5f, -s, 0, 3}, {s, -0.5f, 0, -2}, {0, 0, 1, 1}}},
        {{{-0.5f, s, 0, 3}, {-s, -0.5f, 0, -2}, {0, 0, 1, 1}}}
    };
    const float a = 1 / std::sqrt(5.f), b = 1 / std::sqrt(101.f);
    struct Case {
        SkinWeights skin;
        float position[3], normal[3];
        MeshVertex input{{1, 2, 3}, {0, 2, 0}, {}};
    };
    const Case cases[] = {
        {{{1, 0, 0, 0}, {255, 0, 0, 0}}, {-1, 3, 6}, {-1, 0, 0}},
        {{{1, 0, 0, 2}, {85, 0, 0, 170}}, {-1.f/3, -7.f/3, 4.f/3}, {-a, 0, 2*a}},
        {{{2, 0, 3, 1}, {17, 34, 68, 136}}, {28.f/15, 23.f/15, 51.f/15}, {-8*b, 6*b, b}},
        // Equal rotations at 0 and +/-120 degrees cancel the XY normal.
        {{{0, 4, 5, 0}, {85, 85, 85, 0}}, {3, -2, 4}, {0, 1, 0}},
        {{{0, 0, 0, 3}, {0, 0, 0, 255}}, {5, -5, -2}, {0, 0, 1}, {{2, -4, 1}, {}, {}}}
    };
    constexpr UINT count = 67, padded = 128;
    MeshVertex vertices[padded], result[padded];
    SkinWeights weights[padded];
    for (UINT i = 0; i < padded; ++i) {
        const auto& sample = cases[i % std::size(cases)];
        vertices[i] = sample.input;
        vertices[i].uv[0] = i / 128.f;
        vertices[i].uv[1] = 1 - i / 256.f;
        weights[i] = sample.skin;
    }

    std::string adapter;
    auto device = dx12::create_device(true, adapter);
    Dx12Skinner skinner(device.Get());
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    dx12::ComPtr<ID3D12CommandQueue> queue;
    dx12::check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
    dx12::ComPtr<ID3D12CommandAllocator> allocator;
    auto list = dx12::create_direct_list(device.Get(), allocator, nullptr);
    auto vb = upload(device.Get(), vertices, sizeof(vertices));
    auto wb = upload(device.Get(), weights, sizeof(weights));
    auto bones = upload(device.Get(), palette, sizeof(palette));
    constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    auto output = dx12::buffer(device.Get(), sizeof(result), D3D12_HEAP_TYPE_DEFAULT, uav);
    auto readback = dx12::buffer(device.Get(), sizeof(result), D3D12_HEAP_TYPE_READBACK,
                                 D3D12_RESOURCE_STATE_COPY_DEST);
    // Seed the unused lanes with known data to catch writes past vertex_count.
    dx12::transition(list.Get(), output.Get(), uav, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyBufferRegion(output.Get(), 0, vb.Get(), 0, sizeof(vertices));
    dx12::transition(list.Get(), output.Get(), D3D12_RESOURCE_STATE_COPY_DEST, uav);
    skinner.dispatch(list.Get(), count, vb->GetGPUVirtualAddress(), wb->GetGPUVirtualAddress(),
                     bones->GetGPUVirtualAddress(), output->GetGPUVirtualAddress());
    dx12::transition(list.Get(), output.Get(), uav, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, sizeof(result));
    dx12::execute_and_wait(device.Get(), queue.Get(), list.Get());

    void* mapped = nullptr;
    dx12::check(readback->Map(0, nullptr, &mapped), "Map readback");
    std::memcpy(result, mapped, sizeof(result));
    D3D12_RANGE no_write{};
    readback->Unmap(0, &no_write);
    for (UINT i = 0; i < count; ++i) {
        const auto& expected = cases[i % std::size(cases)];
        for (int k = 0; k < 3; ++k) {
            if (!(std::abs(result[i].position[k] - expected.position[k]) < 1e-5f &&
                  std::abs(result[i].normal[k] - expected.normal[k]) < 1e-5f))
                throw std::runtime_error("position or normal mismatch at vertex " + std::to_string(i));
        }
        if (std::memcmp(result[i].uv, vertices[i].uv, sizeof(vertices[i].uv)))
            throw std::runtime_error("UV mismatch at vertex " + std::to_string(i));
    }
    if (std::memcmp(result + count, vertices + count, (padded - count) * sizeof(MeshVertex)))
        throw std::runtime_error("skinner wrote past vertex_count");
    std::cout << adapter << ": WARP skinning readback passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
