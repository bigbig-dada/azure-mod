#pragma once

#include "dx12_view.hpp"

namespace apmod {

inline constexpr std::uint64_t preview_budget = 512ULL * 1024 * 1024;

CharacterBatch load_preview(const std::filesystem::path& library, const std::vector<std::string>& names);

class PreviewWindow {
public:
    PreviewWindow(const std::filesystem::path& library, const ResidentSet& resources,
                  const std::vector<CharacterModel>& models, bool warp);
    ~PreviewWindow();
    PreviewWindow(const PreviewWindow&) = delete;
    PreviewWindow& operator=(const PreviewWindow&) = delete;

    HWND handle() const { return hwnd; }
    void interact(Dx12View& view, float initial_pose = 0, bool play = true);

private:
    static LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM key, LPARAM param);

    std::wstring title(std::size_t index) const;
    std::filesystem::path library;
    std::vector<std::string> names;
    std::wstring notice;
    bool warp;
    HWND hwnd = nullptr;
    std::size_t slot = 0;
    float yaw = 0;
    float pitch = 0;
    float zoom = 1;
    bool playing = true;
    int drag_x = 0, drag_y = 0;
    bool dirty = true, close = false, reload = false;
    std::array<bool, 4> rigged{};
};

} // namespace apmod
