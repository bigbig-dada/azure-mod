#include "controls.hpp"
#include "dialogs.hpp"
#include "preview_window.hpp"
#include "apmod/mod_index.hpp"
#include "apmod/mod_store.hpp"
#include "apmod/zip_archive.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <objbase.h>
#include <uxtheme.h>

#include <algorithm>
#include <thread>

namespace fs = std::filesystem;

namespace manager {
namespace {

constexpr UINT finished = WM_APP + 1;
constexpr UINT preview_ready = WM_APP + 3;
constexpr UINT preview_closed = WM_APP + 4;
constexpr COLORREF background = RGB(244, 247, 251);
constexpr COLORREF ink = RGB(31, 46, 71);
constexpr COLORREF muted = RGB(81, 99, 125);
constexpr COLORREF accent = RGB(33, 83, 175);
constexpr COLORREF red = RGB(171, 42, 52);
constexpr COLORREF green = RGB(5, 108, 82);

struct Scan {
    apmod::Result<apmod::LibraryIndex> index;
    apmod::Result<std::vector<std::string>> removed;
    std::string focus;
    std::wstring message;
    bool error = false;
};

Scan scan(const fs::path& root, const fs::path& catalog, Control action,
          const fs::path& source, const apmod::ModInfo& selected) {
    Scan result;
    result.focus = selected.name;
    apmod::Status status{true, {}};
    if (action == Install || action == ImportZip || action == Trash) {
        const auto name = apmod::strip_disabled_prefix(source.filename().u8string());
        if (action == ImportZip) {
            auto installed = apmod::install_mod_zip(root, source);
            status = installed.ok ? apmod::Status{true, "Installed ZIP: " + installed.value}
                                  : apmod::Status{false, installed.error};
            result.focus = installed.ok ? "DISABLED_" + installed.value : selected.name;
            result.message = installed.ok ? L"已从 ZIP 导入并保持禁用：" + wide(installed.value)
                                          : L"ZIP 导入未执行：" + wide(installed.error);
        } else {
            status = action == Install ? apmod::install_mod(root, source) : apmod::restore_mod(root, source.u8string());
            result.focus = "DISABLED_" + name;
            result.message = (action == Install ? L"已导入并保持禁用：" : L"已恢复并保持禁用：") + wide(name);
        }
    } else if (action == MoveToTrash || action == Toggle) {
        // A vanished directory must not fall back to another mod with the same display name.
        std::error_code ec;
        if (!fs::is_directory(selected.path, ec)) {
            status = {false, "mod directory changed: " + selected.name};
        } else if (action == MoveToTrash) {
            status = apmod::uninstall_mod(root, selected.name);
            result.message = L"已移入回收区：" + wide(selected.display_name);
        } else {
            status = apmod::set_mod_enabled(root, selected.name, !selected.enabled, {false, true});
            result.focus = selected.enabled ? "DISABLED_" + selected.name : selected.display_name;
            result.message = (selected.enabled ? L"已禁用：" : L"已启用：") + wide(selected.display_name);
        }
    }
    if (!status.ok) {
        result.focus = selected.name;
        result.message = L"操作未执行：" + wide(status.message);
        result.error = true;
    }

    apmod::IndexOptions options;
    options.cache_path = apmod::default_cache_path(root);
    options.use_cache = action == Browse || action == Catalog;
    apmod::Result<apmod::HashCatalog> mapping;
    if (!catalog.empty()) {
        mapping = apmod::load_hash_catalog_file(catalog);
        if (mapping.ok) options.catalog = &mapping.value;
        else {
            result.message += L"  角色表读取失败：" + wide(mapping.error);
            result.error = true;
        }
    }
    result.index = apmod::index_mods_dir(root, options);
    if (!result.index.ok) {
        result.message += L"  无法读取外观库：" + wide(result.index.error);
        result.error = true;
    } else {
        result.removed = apmod::list_removed_mods(root);
        if (!result.removed.ok) {
            result.message += L"  回收区不可用：" + wide(result.removed.error);
            result.error = true;
        }
        auto& mods = result.index.value.mods;
        std::stable_sort(mods.begin(), mods.end(), [](const auto& a, const auto& b) {
            return a.info.display_name < b.info.display_name;
        });
        if (action == Presets && !selected.display_name.empty()) {
            const auto match = std::find_if(mods.begin(), mods.end(), [&](const auto& mod) {
                return mod.info.display_name == selected.display_name;
            });
            if (match != mods.end() && (match + 1 == mods.end() || (match + 1)->info.display_name != selected.display_name))
                result.focus = match->info.name;
        }
        if (result.message.empty()) result.message = mods.empty() ? L"外观库为空，选择“导入外观”添加已解压的 Mod。" :
            L"已更新外观库。启用前会检查资源和冲突。";
        if (options.catalog) result.message += L"  角色表：" + catalog.filename().wstring();
    }
    return result;
}

std::wstring describe(const apmod::IndexedMod& mod) {
    std::wstring text = L"目录：" + wide(mod.info.name) + L"\r\n";
    if (!mod.targets.empty()) {
        text += L"角色：";
        for (size_t i = 0; i < mod.targets.size(); ++i) text += (i ? L"、" : L"") + wide(mod.targets[i]);
        text += L"\r\n";
    }
    text += L"\r\n诊断\r\n";
    if (mod.diagnostics.empty()) text += L"未发现静态问题。\r\n";
    for (const auto& d : mod.diagnostics) {
        text += d.severity == apmod::DiagnosticSeverity::Error ? L"[错误] " : L"[警告] ";
        if (!d.rel_ini.empty()) text += wide(d.rel_ini) + L"\r\n";
        text += wide(d.message) + L"\r\n";
    }
    for (const auto& ini : mod.inis) {
        text += L"\r\n" + wide(ini.rel_ini) + L"\r\n" + std::to_wstring(ini.overrides.size()) +
                L" 条覆盖规则  ·  " + std::to_wstring(ini.resources.size()) + L" 个资源\r\n";
        for (const auto& key : ini.keybinds) text += wide(key.section + ": " + key.key) + L"\r\n";
    }
    return text;
}

std::string view_mods(HWND manager, const fs::path& library, const std::vector<std::string>& names, bool warp) try {
    auto batch = apmod::load_preview(library, names);
    const bool rigged = std::any_of(batch.models.begin(), batch.models.end(),
                                    [](const auto& model) { return !model.bones.empty(); });
    apmod::PreviewWindow window(library, batch.resources, batch.models, warp);
    apmod::Dx12View view(window.handle(), warp, batch.resources, batch.models);
    batch = {};
    PostMessageW(manager, preview_ready, reinterpret_cast<WPARAM>(window.handle()), rigged);
    window.interact(view);
    return {};
} catch (const std::exception& e) {
    return e.what();
}

struct Window {
    HWND hwnd = nullptr, preview = nullptr;
    int dpi = 96;
    HFONT normal = nullptr, title = nullptr, logo = nullptr;
    HIMAGELIST rowHeight = nullptr;
    HBRUSH brush = CreateSolidBrush(background);
    fs::path root, catalog;
    Scan current, pending;
    std::thread worker, viewer;
    std::string preview_error;
    std::vector<size_t> rows;
    bool rebuilding = false, closing = false, status_error = false, comparing = false;

    bool busy() const { return worker.joinable() || (viewer.joinable() && !preview); }

    void status(const std::wstring& message, bool error = false) {
        status_error = error;
        text(StatusLine, message);
    }

    void close() {
        closing = true;
        if (preview) PostMessageW(preview, WM_CLOSE, 0, 0);
        if (!worker.joinable() && !viewer.joinable()) DestroyWindow(hwnd);
        else status(L"当前操作结束后将关闭窗口…");
    }

    ~Window() {
        if (worker.joinable()) worker.join();
        if (viewer.joinable()) viewer.join();
        if (rowHeight) ImageList_Destroy(rowHeight);
        DeleteObject(normal);
        DeleteObject(title);
        DeleteObject(logo);
        DeleteObject(brush);
    }

    int px(int n) const { return MulDiv(n, dpi, 96); }
    HWND get(Control id) const { return GetDlgItem(hwnd, id); }
    void text(Control id, const std::wstring& value) const { SetWindowTextW(get(id), value.c_str()); }

    HFONT font(int size, int weight) const {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    }

    void add(Control id, const wchar_t* type, const wchar_t* label, DWORD style, HFONT face = nullptr) const {
        auto child = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(face ? face : normal), FALSE);
    }

    void create() {
        normal = font(15, FW_NORMAL);
        title = font(19, FW_BOLD);
        logo = font(26, FW_BOLD);
        const DWORD label = SS_NOPREFIX | SS_CENTERIMAGE | SS_ENDELLIPSIS;
        add(Brand, L"STATIC", L"apmod", label, logo);
        add(Library, L"STATIC", L"还未选择 Mod 库", SS_NOPREFIX | SS_CENTERIMAGE | SS_PATHELLIPSIS);
        add(Browse, L"BUTTON", L"打开 Mod 库…", WS_TABSTOP);
        add(Install, L"BUTTON", L"导入外观…", WS_TABSTOP);
        add(Presets, L"BUTTON", L"外观预设…", WS_TABSTOP);
        add(Trash, L"BUTTON", L"回收区", WS_TABSTOP);
        add(Search, L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL);
        Edit_SetCueBannerText(get(Search), L"搜索外观、目录或角色");
        SendMessageW(get(Search), EM_SETMARGINS, EC_LEFTMARGIN, px(8));
        add(Filter, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL);
        for (auto item : {L"全部状态", L"已启用", L"已禁用", L"有问题"})
            SendMessageW(get(Filter), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(get(Filter), CB_SETCURSEL, 0, 0);
        add(Catalog, L"BUTTON", L"加载角色表…", WS_TABSTOP);
        add(Refresh, L"BUTTON", L"刷新", WS_TABSTOP);
        add(Mods, WC_LISTVIEWW, L"外观列表", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_OWNERDATA |
            LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | LVS_SHAREIMAGELISTS);
        auto list = get(Mods);
        SetWindowTheme(list, L"Explorer", nullptr);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        rowHeight = ImageList_Create(1, px(34), ILC_COLOR32, 1, 0);
        ListView_SetImageList(list, rowHeight, LVSIL_SMALL);
        int column = 0;
        for (auto name : {L"外观名称", L"角色", L"状态", L"诊断"}) {
            LVCOLUMNW col{};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(name);
            col.cx = px(90);
            ListView_InsertColumn(list, column++, &col);
        }
        add(Counts, L"STATIC", L"", label);
        add(Integrity, L"BUTTON", L"文件校验…", WS_TABSTOP);
        add(Title, L"STATIC", L"外观详情", label, title);
        const DWORD display = WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL;
        add(Details, L"EDIT", L"", display);
        SendMessageW(get(Details), EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(12), px(8)));
        add(Preview, L"BUTTON", L"3D 预览", WS_TABSTOP);
        add(Compare, L"BUTTON", L"对比预览", WS_TABSTOP);
        add(Warp, L"BUTTON", L"软件 (WARP)", WS_TABSTOP | BS_AUTOCHECKBOX);
        add(Toggle, L"BUTTON", L"启用外观", WS_TABSTOP);
        add(MoveToTrash, L"BUTTON", L"移入回收区…", WS_TABSTOP);
        add(StatusLine, L"EDIT", L"打开 Mod 库管理外观，或直接点“DX12 启动”检查图形后端。", display);
        add(Launch, L"BUTTON", L"DX12 启动…", WS_TABSTOP);
        populate({});
        if (!root.empty()) start(Browse);
    }

    void layout(int width, int height) const {
        const int gap = px(20), top = px(110), bottom = height - px(112);
        const int right = std::max(px(270), width / 3 - gap);
        const int left = width - 3 * gap - right, split = left + 2 * gap;
        auto move = [&](Control id, int x, int y, int w, int h) {
            MoveWindow(get(id), x, y, w, h, TRUE);
        };
        move(Brand, gap, px(12), px(104), px(40));
        move(Library, gap + px(114), px(15), width - px(641), px(36));
        move(Browse, width - gap - px(486), px(15), px(130), px(34));
        move(Install, width - gap - px(346), px(15), px(107), px(34));
        move(Presets, width - gap - px(229), px(15), px(107), px(34));
        move(Trash, width - gap - px(112), px(15), px(112), px(34));
        move(Search, gap, px(70), left - px(306), px(28));
        move(Filter, gap + left - px(296), px(70), px(102), px(180));
        move(Catalog, gap + left - px(184), px(68), px(112), px(32));
        move(Refresh, gap + left - px(64), px(68), px(64), px(32));
        move(Mods, gap, top, left, bottom - top);
        const int fluid = left - px(182);
        ListView_SetColumnWidth(get(Mods), 0, fluid * 3 / 5);
        ListView_SetColumnWidth(get(Mods), 1, fluid * 2 / 5);
        ListView_SetColumnWidth(get(Mods), 2, px(86));
        ListView_SetColumnWidth(get(Mods), 3, px(74));
        move(Counts, gap, bottom + px(10), left - px(118), px(36));
        move(Integrity, gap + left - px(108), bottom + px(10), px(108), px(36));
        move(Title, split, px(64), right, px(38));
        move(Details, split, top, right, bottom - top - px(44));
        const int preview_width = (right - px(126)) / 2;
        move(Preview, split, bottom - px(34), preview_width, px(34));
        move(Compare, split + preview_width + px(6), bottom - px(34), preview_width, px(34));
        move(Warp, split + right - px(114), bottom - px(34), px(114), px(34));
        move(Toggle, split, bottom + px(10), right - px(136), px(36));
        move(MoveToTrash, split + right - px(126), bottom + px(10), px(126), px(36));
        move(StatusLine, gap, bottom + px(58), width - 2 * gap - px(136), px(44));
        move(Launch, width - gap - px(126), bottom + px(58), px(126), px(36));
    }

    const apmod::IndexedMod* item(int row) const {
        if (rebuilding || row < 0 || static_cast<size_t>(row) >= rows.size()) return nullptr;
        return &current.index.value.mods[rows[row]];
    }

    const apmod::IndexedMod* selected() const {
        return item(ListView_GetNextItem(get(Mods), -1, LVNI_SELECTED));
    }

    void selection() const {
        const auto* mod = selected();
        text(Title, mod ? wide(mod->info.display_name) : L"外观详情");
        if (mod) text(Details, describe(*mod));
        else if (root.empty()) text(Details, L"选择存放外观的 Mod 库。\r\n\r\n也可以先打开一个空目录，再导入已解压的外观。");
        else if (!current.index.ok) text(Details, L"无法读取当前目录，请检查路径或重新打开 Mod 库。");
        else if (current.index.value.mods.empty()) text(Details, L"外观库为空。\r\n\r\n导入时会复制文件，原目录保持不变。新外观默认禁用。");
        else text(Details, rows.empty() ? L"没有匹配的外观，请更改搜索或筛选条件。" : L"选择一套外观查看详情。");
        text(Toggle, mod && mod->info.enabled ? L"禁用外观" : L"启用外观");
        EnableWindow(get(Toggle), mod && !busy());
        EnableWindow(get(MoveToTrash), mod && current.removed.ok && !busy());
        const bool can_preview = mod && !worker.joinable() && !viewer.joinable();
        EnableWindow(get(Preview), can_preview);
        EnableWindow(get(Compare), can_preview && current.index.value.mods.size() > 1);
        EnableWindow(get(Warp), can_preview);
    }

    void populate(const std::string& focus) {
        rebuilding = true;
        auto list = get(Mods);
        ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        const auto filter = SendMessageW(get(Filter), CB_GETCURSEL, 0, 0);
        const auto query = search_text(get(Search));
        rows.clear();
        const auto& index = current.index.value;
        int chosen = -1;
        for (size_t i = 0; i < index.mods.size(); ++i) {
            const auto& mod = index.mods[i];
            if ((filter == 1 && !mod.info.enabled) || (filter == 2 && mod.info.enabled) ||
                (filter == 3 && mod.health == apmod::ModHealth::Healthy)) continue;
            if (!matches_search(mod, query)) continue;
            if (mod.info.name == focus) chosen = static_cast<int>(rows.size());
            rows.push_back(i);
        }
        ListView_SetItemCount(list, static_cast<int>(rows.size()));
        if (focus.empty() && !rows.empty()) chosen = 0;
        if (chosen != -1) {
            ListView_SetItemState(list, chosen, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, chosen, FALSE);
        }
        InvalidateRect(list, nullptr, TRUE);
        const auto& stats = index.stats;
        text(Counts, L"显示 " + std::to_wstring(rows.size()) + L" / " + std::to_wstring(stats.total_mods) +
             L"    已启用 " + std::to_wstring(stats.enabled_mods) + L"    错误 " + std::to_wstring(stats.error_count) +
             L"    警告 " + std::to_wstring(stats.warning_count));
        rebuilding = false;
        ready();
    }

    void ready() const {
        selection();
        text(Preview, preview && !comparing ? L"预览中" : L"3D 预览");
        text(Compare, preview && comparing ? L"对比中" : L"对比预览");
        const auto count = current.removed.value.size();
        text(Trash, current.removed.ok ? L"回收区 (" + std::to_wstring(count) + L")" : L"回收区");
        EnableWindow(get(Trash), count != 0);
        EnableWindow(get(Refresh), !root.empty());
        for (auto id : {Search, Filter, Catalog, Install, Presets, Integrity, Mods}) EnableWindow(get(id), current.index.ok);
        EnableWindow(get(Browse), TRUE);
        EnableWindow(get(Launch), TRUE);
    }

    void start(Control action, const fs::path& source = {}) {
        if (busy() || closing) return;
        const auto* mod = selected();
        const bool previewing = action == Preview || action == Compare;
        if ((action == Toggle || action == MoveToTrash || previewing) && !mod) return;
        const auto info = action != Browse && mod ? mod->info : apmod::ModInfo{};
        if (action == Browse || action == Install || action == ImportZip || action == Trash) {
            rebuilding = true;
            text(Search, L"");
            SendMessageW(get(Filter), CB_SETCURSEL, 0, 0);
            rebuilding = false;
        }
        text(Library, root.wstring());
        for (auto id : {Browse, Install, Presets, Integrity, Launch, Search, Filter, Catalog, Refresh, Mods,
                        Toggle, MoveToTrash, Trash, Preview, Compare, Warp})
            EnableWindow(get(id), FALSE);
        if (previewing) {
            const bool warp = SendMessageW(get(Warp), BM_GETCHECK, 0, 0) == BST_CHECKED;
            comparing = action == Compare;
            std::vector<std::string> names{info.name};
            if (comparing) names.push_back(source.u8string());
            status(comparing ? L"正在加载两套外观进行对比…" : L"正在加载 3D 预览：" + wide(info.display_name));
            viewer = std::thread([this, library = info.path.parent_path(), names = std::move(names), warp] {
                preview_error = view_mods(hwnd, library, names, warp);
                PostMessageW(hwnd, preview_closed, 0, 0);
            });
            return;
        }
        status(action == ImportZip ? L"正在解压并检查 ZIP…" :
               action == Install ? L"正在复制并检查外观…" : L"正在检查外观库…");
        worker = std::thread([this, action, source, info] {
            try {
                pending = scan(root, catalog, action, source, info);
            } catch (const std::exception& e) {
                pending = {};
                pending.error = true;
                pending.message = L"操作失败：" + wide(e.what());
            }
            PostMessageW(hwnd, finished, 0, 0);
        });
    }

    void dropped(HDROP drop) {
        if (closing || busy()) return;
        if (root.empty() || !current.index.ok) {
            status(L"请先打开一个 Mod 库，再拖入外观目录或 ZIP 包。", true);
            return;
        }
        if (DragQueryFileW(drop, 0xffffffff, nullptr, 0) != 1) {
            status(L"一次请只拖入一个外观目录或一个 ZIP 包。", true);
            return;
        }
        wchar_t buffer[32768]{};
        constexpr UINT capacity = static_cast<UINT>(sizeof(buffer) / sizeof(buffer[0]));
        const auto length = DragQueryFileW(drop, 0, buffer, capacity);
        if (!length || length >= capacity) {
            status(L"无法读取拖入的路径。", true);
            return;
        }
        const fs::path path(buffer);
        const bool zip = _wcsicmp(path.extension().c_str(), L".zip") == 0;
        const auto question = zip ? L"将解压此 ZIP，校验后复制到外观库：\n\n" :
                                   L"将复制此已解压外观目录到 Mod 库：\n\n";
        const auto message = question + path.wstring() + L"\n\n目标库：\n" + root.wstring() +
                             L"\n\n导入后保持禁用，源文件不变。";
        if (MessageBoxW(hwnd, message.c_str(), zip ? L"确认导入 ZIP" : L"确认导入外观",
                        MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDOK)
            start(zip ? ImportZip : Install, path);
    }

    void command(Control id, WORD event) {
        if (rebuilding || closing || busy() || !IsWindowEnabled(hwnd) || !IsWindowEnabled(get(id))) return;
        if ((id == Search && event == EN_CHANGE) || (id == Filter && event == CBN_SELCHANGE)) {
            populate({});
        } else if (id == Refresh || id == Toggle || id == Preview) {
            start(id);
        } else if (id == Compare) {
            const auto* first = selected();
            if (!first) return;
            const auto second = pick_comparison(hwnd, current.index.value, *first);
            if (!second.empty()) start(id, fs::u8path(second));
        } else if (id == MoveToTrash) {
            const auto* mod = selected();
            if (!mod) return;
            const auto question = L"将以下外观移入当前库的回收区？\n\n" + mod->info.path.wstring() +
                L"\n\n文件不会被删除。恢复后需手动启用。";
            if (MessageBoxW(hwnd, question.c_str(), L"移入回收区", MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDOK)
                start(id);
        } else if (id == Trash) {
            const auto name = pick_removed(hwnd, current.removed.value);
            if (!name.empty()) start(id, fs::u8path(name));
        } else if (id == Launch) {
            inspect_dx12(hwnd);
        } else if (id == Integrity) {
            inspect_integrity(hwnd, root);
        } else if (id == Presets) {
            if (manage_presets(hwnd, root)) start(id);
        } else if (id == Browse || id == Catalog || id == Install) {
            const auto path = choose(hwnd, id == Browse ? Pick::Library : id == Catalog ? Pick::Catalog : Pick::Mod);
            if (path.empty()) return;
            if (id == Install) {
                const auto question = L"仅选择一套已解压的外观。请确认要复制此目录下的全部文件：\n\n" +
                    path.wstring() + L"\n\n目标库：\n" + root.wstring() + L"\n\n导入后保持禁用，原目录不变。";
                if (MessageBoxW(hwnd, question.c_str(), L"确认导入外观", MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDOK)
                    return;
            } else if (id == Browse) {
                root = path;
                catalog.clear();
            } else if (id == Catalog) catalog = path;
            start(id, path);
        }
    }

    LRESULT notify(NMHDR* hdr) const {
        if (hdr->idFrom != Mods) return 0;
        if (hdr->code == LVN_ITEMCHANGED && !rebuilding) {
            auto* change = reinterpret_cast<NMLISTVIEW*>(hdr);
            if ((change->uNewState ^ change->uOldState) & LVIS_SELECTED) selection();
        } else if (hdr->code == LVN_GETDISPINFOW) {
            auto& cell = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
            const auto* mod = item(cell.iItem);
            if (!mod || !(cell.mask & LVIF_TEXT)) return 0;
            std::wstring value;
            switch (cell.iSubItem) {
            case 0: value = wide(mod->info.display_name); break;
            case 1: value = mod->primary_target.empty() ? L"未归类" : wide(mod->primary_target); break;
            case 2: value = mod->info.enabled ? L"已启用" : L"已禁用"; break;
            case 3: value = mod->health == apmod::ModHealth::Error ? L"错误" :
                            mod->health == apmod::ModHealth::Warning ? L"警告" : L"正常"; break;
            }
            lstrcpynW(cell.pszText, value.c_str(), cell.cchTextMax);
        } else if (hdr->code == NM_CUSTOMDRAW) {
            auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(hdr);
            if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
            if (draw->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                auto* mod = item(static_cast<int>(draw->nmcd.dwItemSpec));
                if (!mod) return CDRF_DODEFAULT;
                draw->clrText = ink;
                if (draw->iSubItem == 2) draw->clrText = mod->info.enabled ? green : muted;
                if (draw->iSubItem == 3) draw->clrText = mod->health == apmod::ModHealth::Error ? red :
                    mod->health == apmod::ModHealth::Warning ? RGB(145, 85, 8) : green;
            }
        }
        return 0;
    }
};

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* app = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!app) return DefWindowProcW(hwnd, message, wparam, lparam);
    switch (message) {
    case WM_CREATE:
        app->hwnd = hwnd;
        app->create();
        DragAcceptFiles(hwnd, TRUE);
        return 0;
    case WM_DROPFILES:
        app->dropped(reinterpret_cast<HDROP>(wparam));
        DragFinish(reinterpret_cast<HDROP>(wparam));
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {app->px(870), app->px(490)};
        return 0;
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) app->layout(LOWORD(lparam), HIWORD(lparam));
        return 0;
    case WM_CTLCOLORSTATIC: {
        auto dc = reinterpret_cast<HDC>(wparam);
        const auto id = GetDlgCtrlID(reinterpret_cast<HWND>(lparam));
        const auto color = id == Brand ? accent : id == Library || id == Counts ? muted :
            id == StatusLine && app->status_error ? red : ink;
        SetTextColor(dc, color);
        SetBkColor(dc, id == Details ? RGB(255, 255, 255) : background);
        return reinterpret_cast<LRESULT>(id == Details ? GetStockObject(WHITE_BRUSH) : app->brush);
    }
    case WM_COMMAND:
        app->command(static_cast<Control>(LOWORD(wparam)), HIWORD(wparam));
        return 0;
    case WM_NOTIFY: return app->notify(reinterpret_cast<NMHDR*>(lparam));
    case finished:
        if (!app->worker.joinable()) return 0;
        app->worker.join();
        if (app->closing) app->close();
        else {
            app->current = std::move(app->pending);
            app->status(app->current.message, app->current.error);
            app->populate(app->current.focus);
        }
        return 0;
    case preview_ready:
        if (!app->viewer.joinable() || app->preview) return 0;
        app->preview = reinterpret_cast<HWND>(wparam);
        if (app->closing) app->close();
        else {
            std::wstring hint = L"独立预览不改变启停状态。";
            if (app->comparing) hint += L"按 1、2 或空格切换，";
            hint += L"预览内 F5 重载，拖动或按左右键旋转，R 复位，";
            if (lparam) hint += L"P 播放/暂停，";
            app->status(hint + L"Esc 关闭预览。");
            app->ready();
        }
        return 0;
    case preview_closed:
        if (!app->viewer.joinable()) return 0;
        app->viewer.join();
        app->preview = nullptr;
        app->comparing = false;
        if (app->closing) app->close();
        else if (!app->worker.joinable()) {
            if (app->preview_error.empty()) app->status(app->current.message, app->current.error);
            else app->status(L"无法预览：" + wide(app->preview_error), true);
            app->ready();
        }
        return 0;
    case WM_CLOSE:
        app->close();
        return 0;
    case WM_DESTROY:
        DragAcceptFiles(hwnd, FALSE);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

} // namespace
} // namespace manager

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    using namespace manager;
    Window app;
    int argc = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!args) return 1;
    if (argc >= 2) {
        std::wstring full(32768, L'\0');
        const auto length = GetFullPathNameW(args[1], static_cast<DWORD>(full.size()), full.data(), nullptr);
        if (length && length < full.size()) app.root = full.substr(0, length);
        else app.root = args[1];
    }
    if (argc == 4) app.catalog = args[3];
    const bool valid = argc <= 2 || (argc == 4 && std::wstring(args[2]) == L"--catalog");
    LocalFree(args);
    if (!valid) {
        MessageBoxW(nullptr, L"用法：apmod_manager.exe [Mod库目录 [--catalog 角色表文件]]", L"apmod", MB_ICONERROR);
        return 2;
    }
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    if (!InitCommonControlsEx(&controls) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    app.dpi = static_cast<int>(GetDpiForSystem());
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = L"ApmodManager";
    wc.lpfnWndProc = window_proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = app.brush;
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"apmod  ·  外观管理器", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, app.px(1060), app.px(680), nullptr, nullptr, instance, &app);
    if (hwnd) {
        ShowWindow(hwnd, show);
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_F5) app.command(Refresh, BN_CLICKED);
            else if (!IsDialogMessageW(hwnd, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }
    UnregisterClassW(wc.lpszClassName, instance);
    CoUninitialize();
    return hwnd ? 0 : 1;
}
