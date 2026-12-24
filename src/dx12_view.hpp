#pragma once

#include "apmod/character.hpp"
#include "dx12_util.hpp"
#include "dx12_characters.hpp"

#include <dxgi1_4.h>
#include <array>
#include <optional>

namespace apmod {

class Dx12View {
public:
    static constexpr UINT size = 640;
    using Captures = std::array<std::vector<std::uint32_t>, 3>;

    Dx12View(HWND window, bool warp, const ResidentSet& resources, const std::array<CharacterModel, 2>& models);
    ~Dx12View();
    Dx12View(const Dx12View&) = delete;
    Dx12View& operator=(const Dx12View&) = delete;

    const std::string& adapter() const { return adapter_; }
    const SkinStats& skin_stats() const { return characters_->stats(); }
    bool present(std::size_t slot, float yaw, float pose);
    Captures capture_switch(std::array<float, 3> poses = {}, std::array<std::size_t, 3> slots = {0, 1, 0});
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
    std::optional<Dx12Characters> characters_;
    UINT64 submitted_ = 0;

    void begin(Target& target);
    void draw(const Target& target, std::size_t slot, float yaw, float pose, std::size_t page);
    void submit(Target& target);
};

} // namespace apmod
