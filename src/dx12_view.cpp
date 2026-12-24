#include "dx12_view.hpp"

#include <chrono>
#include <cstring>
#include <stdexcept>

namespace apmod {
using dx12::check;

Dx12View::Dx12View(HWND window, bool warp, const ResidentSet& resources,
                   const std::vector<CharacterModel>& models, UINT64 gpu_budget)
    : device_(dx12::create_device(warp, adapter_)), gpu_budget_(gpu_budget) {
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    check(device_->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue_)), "CreateCommandQueue");
    check(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");

    constexpr auto format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const UINT count = window ? static_cast<UINT>(targets_.size()) : 1;
    if (window) {
        Ptr<IDXGIFactory2> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = desc.Height = size;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = count;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        Ptr<IDXGISwapChain1> chain;
        check(factory->CreateSwapChainForHwnd(queue_.Get(), window, &desc, nullptr, nullptr, &chain),
              "CreateSwapChainForHwnd");
        check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "MakeWindowAssociation");
        check(chain.As(&swap_chain_), "IDXGISwapChain3");
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = count;
    check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtvs_)), "Create RTV heap");
    const auto stride = device_->GetDescriptorHandleIncrementSize(heap.Type);
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    heap.NumDescriptors = 1;
    check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&dsvs_)), "Create DSV heap");

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = size;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    depth_ = dx12::allocate(device_.Get(), desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    device_->CreateDepthStencilView(depth_.Get(), nullptr, dsvs_->GetCPUDescriptorHandleForHeapStart());
    desc.Format = format;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    for (UINT i = 0; i < count; ++i) {
        auto& target = targets_[i];
        if (window) {
            check(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&target.color)), "GetBuffer");
        } else {
            target.color = dx12::allocate(device_.Get(), desc, D3D12_HEAP_TYPE_DEFAULT,
                                          D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        target.rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
        target.rtv.ptr += i * stride;
        device_->CreateRenderTargetView(target.color.Get(), nullptr, target.rtv);
        check(device_->CreateCommandAllocator(queue_desc.Type, IID_PPV_ARGS(&target.allocator)),
              "CreateCommandAllocator");
    }
    check(device_->CreateCommandList(0, queue_desc.Type, targets_[0].allocator.Get(), nullptr,
                                     IID_PPV_ARGS(&list_)), "CreateCommandList");
    check(list_->Close(), "Close initial command list");
    // Query the remaining character budget after the view has allocated its render targets.
    characters_ = std::make_unique<Dx12Characters>(device_.Get(), queue_.Get(), resources, models, gpu_budget);
}

Dx12View::~Dx12View() {
    if (fence_->GetCompletedValue() < submitted_) fence_->SetEventOnCompletion(submitted_, nullptr);
}

bool Dx12View::start_reload(std::function<CharacterBatch()> load) {
    if (reload_busy()) return false;
    // DXGI already counts the live resources; the explicit peak cap must count them too.
    const auto remaining = gpu_budget_ - memory().resident_bytes();
    pending_ = std::async(std::launch::async,
        [load = std::move(load), device = device_, count = characters_->size(), remaining] {
            auto batch = load();
            if (batch.models.size() != count) throw std::runtime_error("preview slot count changed");
            D3D12_COMMAND_QUEUE_DESC desc{};
            desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            Ptr<ID3D12CommandQueue> uploads;
            check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&uploads)), "Create upload queue");
            return std::make_unique<Dx12Characters>(device.Get(), uploads.Get(), batch.resources, batch.models, remaining);
        });
    return true;
}

bool Dx12View::poll_reload() {
    if (retired_ && fence_->GetCompletedValue() >= retire_after_) retired_.reset();
    if (!pending_.valid() || pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    auto next = pending_.get();
    // The upload fence covers only the new set. Draws using the old one may still be queued.
    if (fence_->GetCompletedValue() < submitted_) {
        retire_after_ = submitted_;
        retired_ = std::move(characters_);
    }
    characters_ = std::move(next);
    return true;
}

void Dx12View::begin(Target& target) {
    check(target.allocator->Reset(), "Reset allocator");
    check(list_->Reset(target.allocator.Get(), nullptr), "Reset command list");
}

void Dx12View::draw(const Target& target, std::size_t slot, float yaw, float pose, std::size_t page,
                    float pitch, float zoom) {
    const D3D12_VIEWPORT viewport{0, 0, size, size, 0, 1};
    const D3D12_RECT bounds{0, 0, size, size};
    const auto dsv = dsvs_->GetCPUDescriptorHandleForHeapStart();
    const float background[]{0.055f, 0.082f, 0.14f, 1.0f};
    list_->RSSetViewports(1, &viewport);
    list_->RSSetScissorRects(1, &bounds);
    list_->OMSetRenderTargets(1, &target.rtv, FALSE, &dsv);
    list_->ClearRenderTargetView(target.rtv, background, 0, nullptr);
    list_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    characters_->draw(list_.Get(), slot, yaw, 1.0f, pose, page, pitch, zoom);
}

void Dx12View::submit(Target& target) {
    check(list_->Close(), "Close character draw");
    ID3D12CommandList* batch[]{list_.Get()};
    queue_->ExecuteCommandLists(1, batch);
    check(queue_->Signal(fence_.Get(), submitted_ + 1), "Signal character draw");
    target.last_use = ++submitted_;
}

bool Dx12View::present(std::size_t slot, float yaw, float pose, float pitch, float zoom) {
    const auto page = swap_chain_->GetCurrentBackBufferIndex();
    auto& target = targets_[page];
    const auto completed = fence_->GetCompletedValue();
    if (completed == UINT64_MAX) check(device_->GetDeviceRemovedReason(), "D3D12 device");
    // Keep processing input instead of blocking on a back buffer still in use.
    if (completed < target.last_use) return false;
    begin(target);
    dx12::transition(list_.Get(), target.color.Get(), D3D12_RESOURCE_STATE_PRESENT,
                     D3D12_RESOURCE_STATE_RENDER_TARGET);
    draw(target, slot, yaw, pose, page, pitch, zoom);
    dx12::transition(list_.Get(), target.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                     D3D12_RESOURCE_STATE_PRESENT);
    submit(target);
    check(swap_chain_->Present(1, 0), "Present");
    return true;
}

double Dx12View::benchmark_skin_ms() {
    UINT64 frequency = 0;
    check(queue_->GetTimestampFrequency(&frequency), "GetTimestampFrequency");
    D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
    Ptr<ID3D12QueryHeap> queries;
    check(device_->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)), "Create skin timestamps");
    UINT64 ticks[2];
    auto results = dx12::buffer(device_.Get(), sizeof(ticks), D3D12_HEAP_TYPE_READBACK,
                                D3D12_RESOURCE_STATE_COPY_DEST);
    characters_->reset_stats();
    begin(targets_[0]);
    for (std::size_t i = 0; i < Dx12Characters::palette_count; ++i) {
        if (i == skin_warmup) {
            list_->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
            characters_->reset_stats();
        }
        const auto pose = static_cast<float>(i + 1) / Dx12Characters::palette_count;
        characters_->pose_model(list_.Get(), i % characters_->size(), pose, i);
    }
    list_->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
    list_->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, results.Get(), 0);
    dx12::execute_and_wait(device_.Get(), queue_.Get(), list_.Get());
    void* mapped = nullptr;
    check(results->Map(0, nullptr, &mapped), "Map skin timestamps");
    std::memcpy(ticks, mapped, sizeof(ticks));
    const D3D12_RANGE no_write{};
    results->Unmap(0, &no_write);
    if (!frequency || ticks[1] < ticks[0]) throw std::runtime_error("invalid skin timestamps");
    return 1000.0 * static_cast<double>(ticks[1] - ticks[0]) / static_cast<double>(frequency);
}

Dx12View::Captures Dx12View::capture_switch(std::array<float, 3> poses, std::array<std::size_t, 3> slots,
                                          float pitch, float zoom) {
    auto& target = targets_[0];
    const auto desc = target.color->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    device_->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, nullptr);
    const auto row_pitch = layout.Footprint.RowPitch;
    const UINT64 frame_bytes = static_cast<UINT64>(row_pitch) * size;
    Captures frames;
    auto readback = dx12::buffer(device_.Get(), frame_bytes * frames.size(), D3D12_HEAP_TYPE_READBACK,
                                 D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = target.color.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.pResource = readback.Get();
    dst.PlacedFootprint = layout;
    begin(target);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        draw(target, slots[i], 0, poses[i], i, pitch, zoom);
        dx12::transition(list_.Get(), target.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                         D3D12_RESOURCE_STATE_COPY_SOURCE);
        dst.PlacedFootprint.Offset = i * frame_bytes;
        list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        dx12::transition(list_.Get(), target.color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                         D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    submit(target);
    check(fence_->SetEventOnCompletion(submitted_, nullptr), "Wait for captures");
    check(device_->GetDeviceRemovedReason(), "D3D12 device");
    if (fence_->GetCompletedValue() != submitted_) throw std::runtime_error("incomplete capture");
    for (auto& frame : frames) frame.resize(size * size);
    void* mapped = nullptr;
    check(readback->Map(0, nullptr, &mapped), "Map captures");
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto* start = static_cast<const std::uint8_t*>(mapped) + i * frame_bytes;
        for (UINT y = 0; y < size; ++y) {
            std::memcpy(frames[i].data() + y * size, start + y * row_pitch, size * sizeof(std::uint32_t));
        }
    }
    const D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
    return frames;
}

} // namespace apmod
