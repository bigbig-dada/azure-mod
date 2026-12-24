#pragma once

#include "apmod/character.hpp"
#include "dx12_util.hpp"
#include "dx12_characters.hpp"

#include <dxgi1_4.h>
#include <array>
#include <functional>
#include <future>
#include <memory>

namespace apmod {

struct CharacterBatch {
    ResidentSet resources;
    std::vector<CharacterModel> models;
};

class Dx12View {
public:
    static constexpr UINT size = 640;
    using Captures = std::array<std::vector<std::uint32_t>, 3>;

    Dx12View(HWND window, bool warp, const ResidentSet& resources, const std::vector<CharacterModel>& models,
             UINT64 gpu_budget = UINT64_MAX);
    ~Dx12View();
    Dx12View(const Dx12View&) = delete;
    Dx12View& operator=(const Dx12View&) = delete;

    const std::string& adapter() const { return adapter_; }
    const SkinStats& skin_stats() const { return characters_->stats(); }
    const CharacterMemory& memory() const { return characters_->memory(); }
    bool rigged(std::size_t slot) const { return characters_->rigged(slot); }
    std::size_t part_count(std::size_t slot) const { return characters_->part_count(slot); }
    bool reload_busy() const { return pending_.valid() || retired_; }
    bool start_reload(std::function<CharacterBatch()> load);
    bool poll_reload();
    bool present(std::size_t slot, float yaw, float pose, float pitch = 0, float zoom = 1);
    Captures capture_switch(std::array<float, 3> poses = {}, std::array<std::size_t, 3> slots = {0, 1, 0},
                            float pitch = 0, float zoom = 1);
    static constexpr std::size_t skin_warmup = 4;
    static constexpr std::size_t skin_iterations = Dx12Characters::palette_count - skin_warmup;
    double benchmark_skin_ms();

private:
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Target {
        Ptr<ID3D12Resource> color;
        Ptr<ID3D12CommandAllocator> allocator;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
        UINT64 last_use = 0;
    };

    std::string adapter_;
    Ptr<ID3D12Device> device_;
    Ptr<ID3D12CommandQueue> queue_;
    Ptr<ID3D12Fence> fence_;
    Ptr<IDXGISwapChain3> swap_chain_;
    Ptr<ID3D12DescriptorHeap> rtvs_, dsvs_;
    Ptr<ID3D12Resource> depth_;
    std::array<Target, 2> targets_;
    Ptr<ID3D12GraphicsCommandList> list_;
    const UINT64 gpu_budget_;
    UINT64 submitted_ = 0, retire_after_ = 0;
    std::unique_ptr<Dx12Characters> characters_, retired_;
    std::future<std::unique_ptr<Dx12Characters>> pending_;

    void begin(Target& target);
    void draw(const Target& target, std::size_t slot, float yaw, float pose, std::size_t page,
              float pitch = 0, float zoom = 1);
    void submit(Target& target);
};

} // namespace apmod
