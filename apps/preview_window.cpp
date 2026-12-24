#include "preview_window.hpp"
#include "apmod/mod_store.hpp"

#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace apmod {
namespace {

std::wstring utf8(const std::string& text) {
    const auto size = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
    std::wstring result(count, L'\0');
    if (count) MultiByteToWideChar(CP_UTF8, 0, text.data(), size, result.data(), count);
    return result;
}

} // namespace

LRESULT CALLBACK PreviewWindow::window_proc(HWND window, UINT msg, WPARAM key, LPARAM param) {
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(param);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* input = reinterpret_cast<PreviewWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!input) return DefWindowProcW(window, msg, key, param);
    switch (msg) {
    case WM_CLOSE:
        input->close = true;
        return 0;
    case WM_PAINT:
        ValidateRect(window, nullptr);
        input->dirty = true;
        return 0;
    case WM_LBUTTONDOWN:
        input->drag_x = GET_X_LPARAM(param);
        input->drag_y = GET_Y_LPARAM(param);
        SetCapture(window);
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == window) {
            const int x = GET_X_LPARAM(param);
            const int y = GET_Y_LPARAM(param);
            input->yaw += static_cast<float>(x - input->drag_x) * 0.01f;
            input->pitch = std::clamp(input->pitch + static_cast<float>(y - input->drag_y) * 0.01f,
                                      -1.2f, 1.2f);
            input->drag_x = x;
            input->drag_y = y;
            input->dirty = true;
        }
        return 0;
    case WM_MOUSEWHEEL: {
        const auto delta = static_cast<int>(GET_WHEEL_DELTA_WPARAM(key));
        input->zoom = std::clamp(input->zoom * std::exp(static_cast<float>(delta) / 1200.0f), 0.35f, 3.0f);
        input->dirty = true;
        return 0;
    }
    case WM_KEYDOWN:
        switch (key) {
        case VK_ESCAPE: input->close = true; return 0;
        case '1': input->slot = 0; break;
        case '2':
            if (input->names.size() >= 2) input->slot = 1;
            break;
        case '3':
            if (input->names.size() >= 3) input->slot = 2;
            break;
        case '4':
            if (input->names.size() >= 4) input->slot = 3;
            break;
        case VK_SPACE:
            if (!(param & (1L << 30)) && input->names.size() > 1)
                input->slot = (input->slot + 1) % input->names.size();
            break;
        case VK_F5:
            if (!(param & (1L << 30))) input->reload = true;
            return 0;
        case 'P':
            if (!(param & (1L << 30))) input->playing = !input->playing;
            break;
        case VK_LEFT: input->yaw -= 0.15f; break;
        case VK_RIGHT: input->yaw += 0.15f; break;
        case VK_UP: input->pitch = std::clamp(input->pitch - 0.12f, -1.2f, 1.2f); break;
        case VK_DOWN: input->pitch = std::clamp(input->pitch + 0.12f, -1.2f, 1.2f); break;
        case 'R': input->yaw = input->pitch = 0; input->zoom = 1; break;
        default: return DefWindowProcW(window, msg, key, param);
        }
        input->dirty = true;
        return 0;
    default:
        return DefWindowProcW(window, msg, key, param);
    }
}

CharacterBatch load_preview(const std::filesystem::path& library, const std::vector<std::string>& names) {
    std::error_code ec;
    for (const auto& name : names) {
        if (!std::filesystem::is_directory(library / std::filesystem::u8path(name), ec))
            throw std::runtime_error("mod directory changed: " + name);
    }
    auto loaded = preload_mods(library, names, preview_budget);
    if (!loaded.ok) throw std::runtime_error(loaded.error);
    CharacterBatch batch{std::move(loaded.value), {}};
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (batch.resources.mods[i].name != names[i]) throw std::runtime_error("mod directory changed: " + names[i]);
        auto model = prepare_character_parts(batch.resources, i);
        if (!model.ok) throw std::runtime_error(names[i] + ": " + model.error);
        batch.models.push_back(std::move(model.value));
    }
    return batch;
}

std::wstring PreviewWindow::title(std::size_t index) const {
    auto text = notice + (warp ? L"apmod WARP   |   " : L"apmod   |   ");
    if (names.size() > 1) text += L"[" + std::to_wstring(index + 1) + L"] ";
    text += std::filesystem::u8path(strip_disabled_prefix(names[index])).wstring() + L"   |   ";
    if (names.size() > 1) text += L"1–" + std::to_wstring(names.size()) + L" / 空格 切换    ";
    text += L"F5 重载    拖动旋转/俯仰    滚轮缩放    R 复位";
    if (rigged[index]) text += L"    P 播放/暂停";
    return text + L"    Esc 退出";
}

PreviewWindow::PreviewWindow(const std::filesystem::path& path, const ResidentSet& resources,
                             const std::vector<CharacterModel>& models, bool use_warp)
    : library(std::filesystem::absolute(path)), warp(use_warp) {
    if (models.empty() || models.size() > rigged.size() || models.size() != resources.mods.size())
        throw std::runtime_error("invalid preview selection");
    for (std::size_t i = 0; i < models.size(); ++i) {
        rigged[i] = models[i].rigged();
        names.push_back(resources.mods[i].name);
    }
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = L"ApmodPreview";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    static const ATOM registered = RegisterClassW(&wc);
    if (!registered) throw std::runtime_error("cannot register preview window");
    constexpr DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{0, 0, Dx12View::size, Dx12View::size};
    if (!AdjustWindowRect(&rect, style, FALSE)) throw std::runtime_error("cannot size preview window");
    hwnd = CreateWindowExW(0, wc.lpszClassName, title(0).c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                           rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, this);
    if (!hwnd) throw std::runtime_error("cannot create preview window");
}

PreviewWindow::~PreviewWindow() {
    DestroyWindow(hwnd);
}

void PreviewWindow::interact(Dx12View& view, float initial_pose, bool play) {
    playing = play;
    float pose = initial_pose;
    ShowWindow(hwnd, SW_SHOWNORMAL);
    std::size_t displayed = 0;
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    double phase = std::asin(static_cast<double>(pose));
    bool advancing = false, refreshed = false;
    while (!close) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return;
            DispatchMessageW(&msg);
        }
        if (close) break;
        try {
            if (view.poll_reload()) {
                for (std::size_t i = 0; i < names.size(); ++i) rigged[i] = view.rigged(i);
                refreshed = dirty = true;
            }
            if (reload && view.start_reload([path = library, dirs = names] { return load_preview(path, dirs); })) {
                notice = L"正在重载   |   ";
                SetWindowTextW(hwnd, title(displayed).c_str());
            }
        } catch (const std::exception& e) {
            notice = L"重载失败（保留原外观）：" + utf8(e.what()) + L"   |   ";
            SetWindowTextW(hwnd, title(displayed).c_str());
        }
        reload = false;
        const bool visible = !IsIconic(hwnd);
        const bool animate = visible && playing && rigged[slot];
        const auto now = Clock::now();
        if (animate && advancing) {
            phase += std::chrono::duration<double>(now - last).count() * 2.0;
            pose = static_cast<float>(std::sin(phase));
        }
        advancing = animate;
        last = now;
        if (animate || (visible && dirty)) {
            if (!view.present(slot, yaw, pose, pitch, zoom)) {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
                continue;
            }
            if (slot != displayed || refreshed) {
                if (refreshed) notice = L"已重载   |   ";
                refreshed = false;
                displayed = slot;
                SetWindowTextW(hwnd, title(displayed).c_str());
            }
            dirty = false;
        }
        if (!animate && !view.reload_busy()) {
            WaitMessage();
        } else {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - now);
            if (elapsed.count() < 16)
                MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(16 - elapsed.count()), QS_ALLINPUT);
        }
    }
}

} // namespace apmod
