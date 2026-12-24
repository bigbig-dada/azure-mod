#include "preview.hpp"

#include "apmod/mod_store.hpp"
#include "dx12_view.hpp"

#include <windowsx.h>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace fs = std::filesystem;

namespace {

using apmod::Dx12View;

struct Controls {
    std::size_t slot = 0;
    float yaw = 0;
    float pose = 0;
    bool playing = true;
    std::array<bool, 2> rigged{};
    int drag_x = 0;
    bool dirty = true;
    bool close = false;
    std::array<std::wstring, 2> titles;
};

LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM key, LPARAM param) {
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(param);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* input = reinterpret_cast<Controls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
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
        SetCapture(window);
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == window) {
            const int x = GET_X_LPARAM(param);
            input->yaw += static_cast<float>(x - input->drag_x) * 0.01f;
            input->drag_x = x;
            input->dirty = true;
        }
        return 0;
    case WM_KEYDOWN:
        switch (key) {
        case VK_ESCAPE: input->close = true; return 0;
        case '1': input->slot = 0; break;
        case '2': input->slot = 1; break;
        case VK_SPACE:
            if (!(param & (1L << 30))) input->slot ^= 1;
            break;
        case 'P':
            if (!(param & (1L << 30))) input->playing = !input->playing;
            break;
        case VK_LEFT: input->yaw -= 0.15f; break;
        case VK_RIGHT: input->yaw += 0.15f; break;
        case 'R': input->yaw = 0; break;
        default: return DefWindowProcW(window, msg, key, param);
        }
        input->dirty = true;
        return 0;
    default:
        return DefWindowProcW(window, msg, key, param);
    }
}

using Window = std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)>;

Window make_window(Controls& input) {
    SetProcessDPIAware();
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = L"ApmodPreview";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    if (!RegisterClassW(&wc)) throw std::runtime_error("cannot register preview window");
    constexpr DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{0, 0, Dx12View::size, Dx12View::size};
    if (!AdjustWindowRect(&rect, style, FALSE)) throw std::runtime_error("cannot size preview window");
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, input.titles[0].c_str(), style, CW_USEDEFAULT,
                                CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                nullptr, nullptr, wc.hInstance, &input);
    if (!hwnd) throw std::runtime_error("cannot create preview window");
    return Window(hwnd, DestroyWindow);
}

void interact(HWND window, Dx12View& view, Controls& input) {
    ShowWindow(window, SW_SHOWNORMAL);
    std::size_t displayed = 0;
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    double phase = std::asin(static_cast<double>(input.pose));
    bool advancing = false;
    while (!input.close) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return;
            DispatchMessageW(&msg);
        }
        if (input.close) break;
        const bool visible = !IsIconic(window);
        const bool animate = visible && input.playing && input.rigged[input.slot];
        const auto now = Clock::now();
        if (animate && advancing) {
            phase += std::chrono::duration<double>(now - last).count() * 2.0;
            input.pose = static_cast<float>(std::sin(phase));
        }
        advancing = animate;
        last = now;
        if (animate || (visible && input.dirty)) {
            if (!view.present(input.slot, input.yaw, input.pose)) {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
                continue;
            }
            if (input.slot != displayed) {
                displayed = input.slot;
                SetWindowTextW(window, input.titles[displayed].c_str());
            }
            input.dirty = false;
        }
        if (!animate) {
            WaitMessage();
        } else {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - now);
            if (elapsed.count() < 16)
                MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(16 - elapsed.count()), QS_ALLINPUT);
        }
    }
}

void write_bitmap(const fs::path& path, std::vector<std::uint32_t>& frame) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    info.biSize = sizeof(info);
    info.biWidth = Dx12View::size;
    info.biHeight = -static_cast<LONG>(Dx12View::size);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = Dx12View::size * Dx12View::size * 4;
    file.bfSize = file.bfOffBits + info.biSizeImage;
    for (auto& color : frame) {
        color = (color & 0xff00ff00u) | ((color & 0xff) << 16) | ((color >> 16) & 0xff);
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(frame.data()), info.biSizeImage);
    out.close();
    if (!out) throw std::runtime_error("cannot write " + path.u8string());
}

} // namespace

int run_preview(int argc, char* argv[]) try {
    if (argc < 5 || !argv[1][0]) return 2;
    for (int i : {3, 4}) {
        if (!argv[i][0] || std::string_view(argv[i]).find("--") == 0) return 2;
    }
    bool warp = false, benchmark = false;
    Controls input;
    std::vector<apmod::DrawKey> draws;
    fs::path output;
    for (int i = 5; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--warp" && !warp) warp = true;
        else if (arg == "--bench-skin" && !benchmark) benchmark = true;
        else if (arg == "--draw" && i + 3 < argc) {
            const auto key = apmod::parse_draw_key(argv[i + 1], argv[i + 2], argv[i + 3]);
            if (!key) return 2;
            draws.push_back(*key);
            i += 3;
        } else if (arg == "--pose" && input.playing && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, input.pose);
            if (result.ec != std::errc{} || result.ptr != end || !(input.pose >= -1 && input.pose <= 1)) return 2;
            input.playing = false;
        } else if (arg == "--capture" && output.empty() && i + 1 < argc) {
            const std::string_view dir = argv[++i];
            if (dir.empty() || dir.find("--") == 0) return 2;
            output = fs::u8path(dir);
        } else return 2;
    }
    if (benchmark && (!output.empty() || !input.playing)) return 2;
    if (!draws.empty() && (draws.size() != 2 || output.empty())) return 2;

    auto loaded = apmod::preload_mods(fs::u8path(argv[1]), {argv[3], argv[4]}, 512ULL * 1024 * 1024);
    if (!loaded.ok) throw std::runtime_error(loaded.error);
    std::array<std::size_t, 3> slots{0, 1, 0};
    if (!draws.empty()) {
        apmod::DrawMatcher matcher;
        matcher.reset(std::move(loaded.value.draw_rules));
        for (auto& slot : slots) {
            const auto matched = matcher.match(draws[slot]);
            if (!matched) throw std::runtime_error("no static draw match for --draw " + std::to_string(slot + 1));
            slot = *matched;
        }
        std::cout << "Draw slots (zero-based): " << slots[0] << ' ' << slots[1] << ' ' << slots[2]
                  << " hits=" << matcher.stats().hits << " misses=" << matcher.stats().misses << '\n';
    }
    std::array<apmod::CharacterModel, 2> models;
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& name = loaded.value.mods[i].name;
        auto model = apmod::prepare_character(loaded.value, i);
        if (!model.ok) throw std::runtime_error(name + ": " + model.error);
        models[i] = std::move(model.value);
        const auto& texture = loaded.value.assets[models[i].texture];
        std::cout << "[" << i + 1 << "] " << name << "  vertices=" << models[i].vertices.size()
                  << " triangles=" << models[i].indices.size() / 3 << " texture=" << texture.dds->width
                  << 'x' << texture.dds->height << " bones=" << models[i].bones.size() << '\n';
        input.rigged[i] = !models[i].bones.empty();
        if (benchmark && !input.rigged[i]) throw std::runtime_error("--bench-skin requires two rigged models");
        input.titles[i] = L"apmod   |   " + fs::u8path(apmod::strip_disabled_prefix(name)).wstring() +
                          L"   |   1 / 2 / 空格 切换    拖动旋转    R 复位";
        if (input.rigged[i]) input.titles[i] += L"    P 播放/暂停";
        input.titles[i] += L"    Esc 退出";
    }
    Window window(nullptr, DestroyWindow);
    if (output.empty() && !benchmark) window = make_window(input);
    Dx12View view(window.get(), warp, loaded.value, models);
    models = {};
    loaded.value = {};
    std::cout << "DX12: " << view.adapter() << std::endl;
    if (benchmark) {
        const auto ms = view.benchmark_skin_ms();
        std::cout << "GPU skin: warmup=" << Dx12View::skin_warmup << " dispatches="
                  << view.skin_stats().dispatches - Dx12View::skin_warmup << " gpu_ms=" << ms
                  << " mean_us=" << ms * 1000 / Dx12View::skin_iterations << '\n';
        return 0;
    }
    if (window) {
        interact(window.get(), view, input);
    } else {
        auto frames = view.capture_switch({input.pose, input.pose, input.pose}, slots);
        if (frames[0] != frames[2]) throw std::runtime_error("A/B/A switch did not restore the first frame");
        if (!fs::create_directory(output)) throw std::runtime_error("output directory already exists");
        write_bitmap(output / "01-A.bmp", frames[0]);
        write_bitmap(output / "02-B.bmp", frames[1]);
        write_bitmap(output / "03-A.bmp", frames[2]);
        std::cout << "A/B/A capture: " << output.u8string() << " (first frame restored)\n";
    }
    std::cout << "GPU skin: dispatches=" << view.skin_stats().dispatches
              << " reused=" << view.skin_stats().reused << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Error: preview: " << e.what() << '\n';
    return 1;
}
