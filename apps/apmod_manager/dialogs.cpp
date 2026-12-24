#include "dialogs.hpp"
#include "apmod/integrity.hpp"
#include "apmod/mod_store.hpp"
#include "apmod/presets.hpp"
#include "apmod/unity_launch.hpp"

#include <commctrl.h>
#include <dlgs.h>
#include <shobjidl.h>
#include <algorithm>
#include <thread>

namespace manager {

std::wstring wide(const std::string& text) {
    const auto size = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
    std::wstring result(count, L'\0');
    if (count) MultiByteToWideChar(CP_UTF8, 0, text.data(), size, result.data(), count);
    return result;
}

std::wstring search_text(HWND edit) {
    std::wstring query(GetWindowTextLengthW(edit) + 1, L'\0');
    query.resize(GetWindowTextW(edit, query.data(), static_cast<int>(query.size())));
    return query;
}

bool matches_search(const apmod::IndexedMod& mod, const std::wstring& query) {
    auto matches = [&](const std::string& field) {
        return FindStringOrdinal(FIND_FROMSTART, wide(field).c_str(), -1, query.c_str(), -1, TRUE) >= 0;
    };
    return query.empty() || matches(mod.info.name) || std::any_of(mod.targets.begin(), mod.targets.end(), matches);
}

std::filesystem::path choose(HWND owner, Pick action) {
    IFileDialog* dialog = nullptr;
    const bool save = action == Pick::Backup || action == Pick::SaveManifest;
    const bool manifest = action == Pick::SaveManifest || action == Pick::CheckManifest;
    const auto& type = save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
    if (FAILED(CoCreateInstance(type, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        MessageBoxW(owner, L"无法打开系统文件选择器。", L"apmod", MB_ICONERROR);
        return {};
    }
    FILEOPENDIALOGOPTIONS flags = FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT | FOS_PATHMUSTEXIST;
    if (action == Pick::Catalog) {
        flags |= FOS_FILEMUSTEXIST;
        dialog->SetTitle(L"选择角色 Hash 映射表");
    } else if (action == Pick::Player || action == Pick::Log) {
        const bool player = action == Pick::Player;
        flags |= FOS_FILEMUSTEXIST | FOS_NODEREFERENCELINKS;
        const auto filter = player ? COMDLG_FILTERSPEC{L"Unity 程序 (*.exe)", L"*.exe"}
                                   : COMDLG_FILTERSPEC{L"Unity 日志 (*.log;*.txt)", L"*.log;*.txt"};
        dialog->SetFileTypes(1, &filter);
        dialog->SetTitle(player ? L"选择允许直接启动的 Unity 程序" : L"选择要离线检查的 Unity 日志");
        dialog->SetOkButtonLabel(player ? L"核对程序" : L"检查日志");
    } else if (manifest || action == Pick::Backup || action == Pick::Restore) {
        flags |= save ? FOS_NOTESTFILECREATE : FOS_FILEMUSTEXIST;
        const auto filter = manifest ? COMDLG_FILTERSPEC{L"文件校验清单 (*.apcheck)", L"*.apcheck"}
                                     : COMDLG_FILTERSPEC{L"apmod 预设备份 (*.apbak)", L"*.apbak"};
        dialog->SetFileTypes(1, &filter);
        dialog->SetDefaultExtension(manifest ? L"apcheck" : L"apbak");
        if (manifest) {
            dialog->SetTitle(save ? L"保存文件校验清单到 Mod 库外的新文件" : L"选择要比对的文件校验清单");
            dialog->SetOkButtonLabel(save ? L"保存清单" : L"开始比对");
        } else {
            dialog->SetTitle(save ? L"备份全部预设到 Mod 库外的新文件" : L"选择要恢复的预设备份");
            dialog->SetOkButtonLabel(save ? L"保存备份" : L"预览恢复");
        }
    } else {
        flags |= FOS_PICKFOLDERS;
        dialog->SetTitle(action == Pick::Library ? L"选择 Mod 库根目录" : L"选择已解压的单套外观目录");
        dialog->SetOkButtonLabel(action == Pick::Library ? L"打开库" : L"选择外观目录");
    }
    std::filesystem::path path;
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->SetOptions(flags)) && SUCCEEDED(dialog->Show(owner)) &&
        SUCCEEDED(dialog->GetResult(&item))) {
        PWSTR name = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            path = name;
            CoTaskMemFree(name);
        }
        item->Release();
    }
    dialog->Release();
    return path;
}

namespace {

bool fill_list(HWND dialog, const std::vector<std::string>& names, const std::string& focus = {}) {
    auto list = GetDlgItem(dialog, lst1);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    auto dc = GetDC(list);
    auto previous = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
    LONG width = 0;
    LRESULT selected = 0;
    for (const auto& name : names) {
        const auto value = wide(name);
        const auto row = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value.c_str()));
        if (row < 0) break;
        if (name == focus) selected = row;
        SIZE size{};
        GetTextExtentPoint32W(dc, value.c_str(), static_cast<int>(value.size()), &size);
        width = std::max(width, size.cx);
    }
    SelectObject(dc, previous);
    ReleaseDC(list, dc);
    SendMessageW(list, LB_SETHORIZONTALEXTENT, width + 8, 0);
    SendMessageW(list, LB_SETCURSEL, selected, 0);
    return static_cast<size_t>(SendMessageW(list, LB_GETCOUNT, 0, 0)) == names.size();
}

INT_PTR list_action(HWND dialog, UINT message, WPARAM wparam) {
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        const auto row = SendDlgItemMessageW(dialog, lst1, LB_GETCURSEL, 0, 0);
        if (row != LB_ERR) EndDialog(dialog, row + 1);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(dialog, 0);
        return TRUE;
    }
    return FALSE;
}

INT_PTR CALLBACK trash_dialog(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        const auto& names = *reinterpret_cast<const std::vector<std::string>*>(lparam);
        if (!fill_list(dialog, names)) EndDialog(dialog, -1);
        return TRUE;
    }
    return list_action(dialog, message, wparam);
}

struct ComparisonDialog {
    const apmod::LibraryIndex& library;
    const apmod::IndexedMod& first;
    std::vector<const apmod::IndexedMod*> rows;

    static std::string label(const apmod::IndexedMod& mod) {
        auto text = mod.info.display_name;
        if (!mod.primary_target.empty()) text += u8"    ·    " + mod.primary_target;
        return text + (mod.info.enabled ? u8"    ·    已启用" : u8"    ·    已禁用");
    }

    void filter(HWND hwnd) {
        const auto query = search_text(GetDlgItem(hwnd, edt1));
        rows.clear();
        std::vector<std::string> labels;
        for (const auto& mod : library.mods) {
            if (&mod == &first || !matches_search(mod, query)) continue;
            rows.push_back(&mod);
            labels.push_back(label(mod));
        }
        if (!fill_list(hwnd, labels)) {
            EndDialog(hwnd, -1);
            return;
        }
        EnableWindow(GetDlgItem(hwnd, IDOK), !rows.empty());
        SetDlgItemTextW(hwnd, stc2, rows.empty() ? L"没有匹配的其他外观，请更改搜索条件。" :
            L"按 1、2 或空格切换两套外观。预览不会改变启停状态。");
    }
};

INT_PTR CALLBACK comparison_dialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto* app = reinterpret_cast<ComparisonDialog*>(lparam);
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        SetDlgItemTextW(hwnd, stc1, (L"第 1 套：" + wide(app->label(app->first))).c_str());
        SendDlgItemMessageW(hwnd, edt1, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"在全库搜索外观、目录或角色"));
        app->filter(hwnd);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == edt1 && HIWORD(wparam) == EN_CHANGE) {
        reinterpret_cast<ComparisonDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER))->filter(hwnd);
        return TRUE;
    }
    return list_action(hwnd, message, wparam);
}

constexpr UINT finished = WM_APP + 2;

bool show_result(HWND hwnd, const std::wstring& heading, const std::wstring& details) {
    const bool complete = SetDlgItemTextW(hwnd, edt2, details.c_str()) &&
        static_cast<size_t>(GetWindowTextLengthW(GetDlgItem(hwnd, edt2))) == details.size();
    SetDlgItemTextW(hwnd, stc1, complete ? heading.c_str() : L"无法完整显示结果");
    return complete;
}

struct IntegrityDialog {
    std::filesystem::path root;
    std::thread worker;
    apmod::IntegrityProgress progress;
    std::wstring heading, details;

    ~IntegrityDialog() {
        if (worker.joinable()) {
            progress.stop = true;
            worker.join();
        }
    }

    void run(const std::filesystem::path& file, bool save) {
        if (save) {
            auto result = apmod::save_integrity(root, file, &progress);
            heading = result.ok ? L"清单已保存" : L"未保存清单";
            details = result.ok ? L"已记录 " + std::to_wstring(result.value) + L" 个文件的路径和 SHA-256。清单不含文件内容。"
                                : wide(result.error);
        } else {
            auto result = apmod::check_integrity(root, file, &progress);
            if (!result.ok) {
                heading = L"未能完成校验";
                details = wide(result.error);
            } else {
                const auto& report = result.value;
                heading = report.matches() ? L"与清单一致" : L"发现文件差异";
                details = L"当前 " + std::to_wstring(report.files) + L" 个文件，新增 " + std::to_wstring(report.added.size()) +
                          L"，修改 " + std::to_wstring(report.modified.size()) + L"，缺失 " + std::to_wstring(report.missing.size()) + L"。\r\n";
                for (const auto& path : report.added) details += L"\r\n新增    " + wide(path);
                for (const auto& path : report.modified) details += L"\r\n修改    " + wide(path);
                for (const auto& path : report.missing) details += L"\r\n缺失    " + wide(path);
            }
        }
        details += L"\r\n\r\n清单：" + file.wstring() + L"\r\n外观库：" + root.wstring();
    }

    void start(HWND hwnd, bool save) {
        const auto file = choose(hwnd, save ? Pick::SaveManifest : Pick::CheckManifest);
        if (file.empty()) return;
        EnableWindow(GetDlgItem(hwnd, psh1), FALSE);
        EnableWindow(GetDlgItem(hwnd, psh2), FALSE);
        SetDlgItemTextW(hwnd, IDCANCEL, L"停止并关闭");
        SetDlgItemTextW(hwnd, stc1, L"正在扫描全库…");
        SetDlgItemTextW(hwnd, edt2, file.c_str());
        progress.files = 0;
        SetTimer(hwnd, 1, 200, nullptr);
        worker = std::thread([this, hwnd, save, file] {
            try {
                run(file, save);
            } catch (const std::exception& e) {
                heading = L"操作失败";
                details = wide(e.what());
            }
            PostMessageW(hwnd, finished, 0, 0);
        });
    }
};

INT_PTR CALLBACK integrity_dialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        const auto& root = reinterpret_cast<IntegrityDialog*>(lparam)->root;
        SetDlgItemTextW(hwnd, stc2, (L"外观库：" + root.wstring()).c_str());
        SetDlgItemTextW(hwnd, edt2, L"确认外观文件可信后，点“保存清单”在库外创建新文件。\r\n\r\n"
            L"点“比对清单”查看新增、修改和缺失的文件。校验包含已禁用的外观，不受搜索和筛选影响，不含回收区。\r\n\r\n"
            L"仅切换启停状态不算修改。校验不会修复或删除文件。");
        return TRUE;
    }
    auto* app = reinterpret_cast<IntegrityDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!app) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (app->worker.joinable()) {
            app->progress.stop = true;
            SetDlgItemTextW(hwnd, stc1, L"正在停止…");
        } else EndDialog(hwnd, 0);
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wparam) == psh1 || LOWORD(wparam) == psh2)) {
        if (!app->worker.joinable() && IsWindowEnabled(hwnd)) app->start(hwnd, LOWORD(wparam) == psh1);
        return TRUE;
    }
    if (message == WM_TIMER && app->worker.joinable() && !app->progress.stop) {
        const auto text = L"正在扫描全库…  已读取 " + std::to_wstring(app->progress.files.load()) + L" 个文件";
        SetDlgItemTextW(hwnd, stc1, text.c_str());
        return TRUE;
    }
    if (message == finished && app->worker.joinable()) {
        KillTimer(hwnd, 1);
        app->worker.join();
        if (app->progress.stop) EndDialog(hwnd, 0);
        else {
            show_result(hwnd, app->heading, app->details);
            SetDlgItemTextW(hwnd, IDCANCEL, L"关闭");
            EnableWindow(GetDlgItem(hwnd, psh1), TRUE);
            EnableWindow(GetDlgItem(hwnd, psh2), TRUE);
        }
        return TRUE;
    }
    return FALSE;
}

bool player_info(const std::filesystem::path& file, BY_HANDLE_FILE_INFORMATION& info) {
    const auto handle = CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    const bool ok = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    return ok && !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

struct LaunchDialog {
    std::filesystem::path program;
    BY_HANDLE_FILE_INFORMATION selected{};
    std::thread worker;
    std::atomic_bool stop{false}, session_ready{false};
    std::wstring session, heading, details;

    ~LaunchDialog() {
        if (worker.joinable()) {
            stop = true;
            worker.join();
        }
    }

    void reset(HWND hwnd) {
        program.clear();
        EnableWindow(GetDlgItem(hwnd, IDOK), FALSE);
        show_result(hwnd, L"启动并核对 DX12，或检查已有日志",
            L"只选择可信、允许直接启动的本地 Unity 程序。核对完整路径后，点“确认启动”请求 DX12。\r\n\r\n"
            L"若须通过官方启动器进入，请等游戏画面出现后点“检查日志”，选择本次的 Player.log。\r\n\r\n"
            L"离线检查不会启动程序，也不能确认日志属于哪次启动。");
    }

    void run(const std::filesystem::path& file, bool live) {
        apmod::Result<apmod::Direct3DVersion> result;
        if (live) {
            BY_HANDLE_FILE_INFORMATION current{};
            heading = L"未启动程序";
            if (!player_info(file, current) || current.dwVolumeSerialNumber != selected.dwVolumeSerialNumber ||
                current.nFileIndexHigh != selected.nFileIndexHigh || current.nFileIndexLow != selected.nFileIndexLow ||
                current.nFileSizeHigh != selected.nFileSizeHigh || current.nFileSizeLow != selected.nFileSizeLow ||
                CompareFileTime(&current.ftLastWriteTime, &selected.ftLastWriteTime) != 0) {
                details = L"程序已更改或无法访问，请重新选择。\r\n\r\n" + file.wstring();
                return;
            }
            if (stop) return;
            auto launch = apmod::launch_dx12(file);
            if (!launch.ok) {
                details = wide(launch.error) + L"\r\n\r\n程序：" + file.wstring();
                return;
            }
            session = L"进程 ID：" + std::to_wstring(launch.value.pid) + L"\r\n程序：" + file.wstring() +
                      L"\r\n本次日志：" + launch.value.log.wstring();
            session_ready = true;
            result = apmod::wait_for_direct3d(launch.value, std::chrono::seconds(60), &stop);
        } else {
            session = L"日志：" + file.wstring() + L"\r\n\r\n仅表示这份日志的记录，无法确认是否属于当前进程。";
            result = apmod::detect_direct3d(file, apmod::LogMode::Offline, &stop);
        }
        heading = live ? L"本次启动：" : L"离线日志：";
        if (result.ok) {
            heading += result.value.major == 12 ? L"已确认 DX12" : L"使用 DX11，未启用 DX12";
            details = L"第 " + std::to_wstring(result.value.line) + L" 行记录了 Direct3D " +
                      std::to_wstring(result.value.major) + L"。";
        } else {
            heading += L"未能确认图形后端";
            details = live ? L"请确认客户端允许直接启动并支持独立日志。" : L"请检查路径和图形初始化记录。";
            details += L"\r\n" + wide(result.error);
        }
        details += L"\r\n\r\n" + session;
    }

    void start(HWND hwnd, const std::filesystem::path& file, bool live) {
        for (auto id : {psh1, psh2, IDOK}) EnableWindow(GetDlgItem(hwnd, id), FALSE);
        show_result(hwnd, live ? L"正在启动 Unity 程序…" : L"正在检查离线日志…", file.wstring());
        SetDlgItemTextW(hwnd, IDCANCEL, L"停止检查并关闭");
        session_ready = false;
        if (live) SetTimer(hwnd, 1, 150, nullptr);
        worker = std::thread([this, hwnd, file, live] {
            try {
                run(file, live);
            } catch (const std::exception& e) {
                heading = L"操作失败";
                details = wide(e.what());
            }
            PostMessageW(hwnd, finished, 0, 0);
        });
        program.clear();
    }

    void pick(HWND hwnd, bool player) {
        if (!program.empty()) reset(hwnd);
        const auto file = choose(hwnd, player ? Pick::Player : Pick::Log);
        if (file.empty()) return;
        if (!player) {
            start(hwnd, file, false);
            return;
        }
        auto resolved = apmod::resolve_unity_player(file);
        if (!resolved.ok) {
            show_result(hwnd, L"无法选择此程序", L"请选择本地 Unity Player，不能选择更新器或快捷方式。\r\n" +
                        wide(resolved.error) + L"\r\n\r\n" + file.wstring());
            return;
        }
        if (!player_info(resolved.value, selected)) {
            show_result(hwnd, L"无法访问此程序", resolved.value.wstring());
            return;
        }
        if (show_result(hwnd, L"请核对程序路径，确认可信后再启动",
            resolved.value.wstring() + L"\r\n\r\n将使用 -force-d3d12 请求 DX12，并用 -logFile 指定新日志。"
            L"\r\n\r\n请勿运行 Mod 包内的程序。若需要官方启动器，请改用“检查日志”。")) {
            program = std::move(resolved.value);
            EnableWindow(GetDlgItem(hwnd, IDOK), TRUE);
        }
    }
};

INT_PTR CALLBACK launch_dialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        reinterpret_cast<LaunchDialog*>(lparam)->reset(hwnd);
        SetFocus(GetDlgItem(hwnd, psh1));
        return FALSE;
    }
    auto* app = reinterpret_cast<LaunchDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!app) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (!IsWindowEnabled(hwnd)) return TRUE;
        if (app->worker.joinable()) {
            app->stop = true;
            SetDlgItemTextW(hwnd, stc1, L"正在停止检查…");
        } else EndDialog(hwnd, 0);
        return TRUE;
    }
    if (message == WM_COMMAND && !app->worker.joinable() && IsWindowEnabled(hwnd)) {
        const auto id = LOWORD(wparam);
        if (id == psh1 || id == psh2) app->pick(hwnd, id == psh1);
        else if (id == IDOK && !app->program.empty()) app->start(hwnd, app->program, true);
        return TRUE;
    }
    if (message == WM_TIMER && app->worker.joinable() && !app->stop && app->session_ready.exchange(false)) {
        KillTimer(hwnd, 1);
        show_result(hwnd, L"正在核对本次启动日志…（最多等待 60 秒）", app->session);
        return TRUE;
    }
    if (message == finished && app->worker.joinable()) {
        KillTimer(hwnd, 1);
        app->worker.join();
        if (app->stop) EndDialog(hwnd, 0);
        else {
            show_result(hwnd, app->heading, app->details);
            SetDlgItemTextW(hwnd, IDCANCEL, L"关闭");
            EnableWindow(GetDlgItem(hwnd, psh1), TRUE);
            EnableWindow(GetDlgItem(hwnd, psh2), TRUE);
        }
        return TRUE;
    }
    return FALSE;
}

enum class Action { Load, Save, Apply, Undo, Backup, Restore };

struct PresetDialog {
    HWND hwnd = nullptr;
    std::filesystem::path root;
    std::thread worker;
    bool closing = false, refresh = false, can_undo = false;
    apmod::Result<std::vector<std::string>> names;
    std::string name;
    Action pending = Action::Load;
    std::vector<apmod::ModChange> changes;
    std::filesystem::path file;
    apmod::PresetRestorePlan restore;
    std::wstring heading, details;

    ~PresetDialog() {
        if (worker.joinable()) worker.join();
    }

    void show() {
        if (!show_result(hwnd, heading, details)) pending = Action::Load;
        const wchar_t* label = L"确认切换";
        if (pending == Action::Undo) label = L"确认撤销";
        if (pending == Action::Save) label = L"确认覆盖";
        if (pending == Action::Restore) {
            label = !restore.damaged_copy.empty() ? L"确认修复" :
                    restore.replaced.empty() ? L"确认合并" : L"确认替换";
        }
        SetDlgItemTextW(hwnd, IDOK, label);
        EnableWindow(GetDlgItem(hwnd, IDOK), pending != Action::Load);
        EnableWindow(GetDlgItem(hwnd, psh1), names.ok && GetWindowTextLengthW(GetDlgItem(hwnd, edt1)) > 0);
        EnableWindow(GetDlgItem(hwnd, psh2), names.ok && !names.value.empty());
        EnableWindow(GetDlgItem(hwnd, psh3), names.ok && can_undo);
        EnableWindow(GetDlgItem(hwnd, psh4), names.ok && !names.value.empty());
        EnableWindow(GetDlgItem(hwnd, psh5), TRUE);
        EnableWindow(GetDlgItem(hwnd, lst1), names.ok && !names.value.empty());
        EnableWindow(GetDlgItem(hwnd, edt1), names.ok);
    }

    void reset() {
        pending = Action::Load;
        if (!names.ok) {
            heading = L"预设不可用";
            details = L"无法读取本地预设。可选择“恢复备份”查看修复方案。\r\n\r\n" + wide(names.error);
            return;
        }
        heading = L"操作预览";
        details = names.value.empty() ? L"还没有预设。输入名称保存组合，或从备份恢复。" :
            L"选中预设后点击“预览切换”。\r\n\r\n“备份全部”只保存预设，不包含外观文件。恢复前可核对变更。";
    }

    void merge(bool confirm) {
        auto result = apmod::restore_presets(root, file, {true, !confirm, confirm ? &restore : nullptr});
        if (!result.ok) {
            heading = L"未恢复，请检查后重新预览";
            details = wide(result.error);
            return;
        }
        restore = std::move(result.value);
        const bool changed = !restore.added.empty() || !restore.replaced.empty();
        if (!confirm && changed) pending = Action::Restore;
        heading = confirm ? L"预设已恢复" : changed ? L"恢复预览" : L"无需恢复";
        details = L"新增 " + std::to_wstring(restore.added.size()) + L" 项，替换 " +
                  std::to_wstring(restore.replaced.size()) + L" 项。不会切换外观。\r\n";
        if (!restore.damaged_copy.empty()) {
            heading = confirm ? L"预设已修复" : L"修复预览";
            details += L"本地预设损坏，无法合并。原文件另存为：\r\n" + restore.damaged_copy.wstring() + L"\r\n";
        }
        for (const auto& item : restore.replaced) details += L"\r\n替换同名  " + wide(item);
        for (const auto& item : restore.added) details += L"\r\n新增  " + wide(item);
        for (const auto& item : restore.unchanged) details += L"\r\n内容相同  " + wide(item);
        for (const auto& item : restore.kept) details += L"\r\n保留本地  " + wide(item);
        details += L"\r\n\r\n备份：" + file.wstring() + L"\r\n目标库：" + restore.library.wstring();
    }

    void perform(Action action, bool confirm) {
        pending = Action::Load;
        if (action == Action::Backup) {
            const auto saved = apmod::backup_presets(root, file);
            heading = saved.ok ? L"预设已备份" : L"未备份";
            details = saved.ok ? L"全部预设已保存到：\r\n" + file.wstring() +
                                L"\r\n\r\n备份不包含外观文件或撤销记录。" : wide(saved.message);
        } else if (action == Action::Restore) {
            merge(confirm);
            if (pending == Action::Restore) return;
        } else if (action == Action::Save) {
            const auto saved = apmod::save_preset(root, name, confirm);
            heading = saved.ok ? L"预设已保存" : L"未保存";
            details = saved.ok ? wide(name) + L"\r\n\r\n已记录整个库的启停状态。" : wide(saved.message);
        } else if (action == Action::Apply || action == Action::Undo) {
            const bool undo = action == Action::Undo;
            const apmod::PresetSwitchOptions options{!confirm, true, confirm ? &changes : nullptr};
            auto result = undo ? apmod::undo_preset(root, options) : apmod::apply_preset(root, name, options);
            refresh = refresh || confirm || !result.ok;
            if (!result.ok) {
                heading = L"未能完成，请检查后重新预览";
                details = wide(result.error);
            } else if (result.value.empty()) {
                heading = L"无需切换";
                details = L"当前组合已符合预设：" + wide(name);
            } else {
                changes = std::move(result.value);
                if (!confirm) pending = action;
                heading = confirm ? (undo ? L"已撤销切换" : L"已切换预设") : (undo ? L"撤销预览" : L"切换预览");
                details = undo ? L"撤销上一次预设切换" : L"预设：" + wide(name);
                details += L"\r\n共 " + std::to_wstring(changes.size()) + L" 项变更\r\n";
                for (const auto& change : changes) {
                    details += apmod::is_disabled_name(change.to) ? L"\r\n禁用  " : L"\r\n启用  ";
                    details += wide(change.from) + L"  →  " + wide(change.to);
                }
            }
            if (!confirm && result.ok) return;
        }
        names = apmod::list_presets(root, &can_undo);
        if (action == Action::Load) reset();
        else if (!names.ok) details += L"\r\n\r\n预设列表读取失败：" + wide(names.error);
    }

    void start(Action action, bool confirm = false) {
        for (auto id : {edt1, lst1, psh1, psh2, psh3, psh4, psh5, IDOK}) EnableWindow(GetDlgItem(hwnd, id), FALSE);
        SetDlgItemTextW(hwnd, stc1, L"正在处理…");
        SetDlgItemTextW(hwnd, edt2, L"");
        worker = std::thread([this, action, confirm] {
            try {
                perform(action, confirm);
            } catch (const std::exception& e) {
                pending = Action::Load;
                heading = L"操作失败";
                details = wide(e.what());
                refresh = true;
            }
            PostMessageW(hwnd, finished, 0, 0);
        });
    }

    void command(WORD id, WORD event) {
        if (worker.joinable() || !IsWindowEnabled(hwnd) || !IsWindowEnabled(GetDlgItem(hwnd, id))) return;
        if (id == psh4 || id == psh5) {
            if (pending != Action::Load) {
                reset();
                show();
            }
            file = choose(hwnd, id == psh4 ? Pick::Backup : Pick::Restore);
            if (!file.empty()) start(id == psh4 ? Action::Backup : Action::Restore);
        } else if ((id == edt1 && event == EN_CHANGE) || (id == lst1 && event == LBN_SELCHANGE)) {
            reset();
            show();
        } else if (id == psh1) {
            wchar_t input[256]{};
            GetDlgItemTextW(hwnd, edt1, input, 256);
            const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input, -1, nullptr, 0, nullptr, nullptr);
            if (bytes <= 1 || std::wstring(input).find_first_not_of(L" \t") == std::wstring::npos) {
                reset();
                details = L"请输入有效的预设名称。";
                show();
                return;
            }
            name.resize(bytes);
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input, -1, name.data(), bytes, nullptr, nullptr);
            name.pop_back();
            if (std::find(names.value.begin(), names.value.end(), name) == names.value.end()) {
                start(Action::Save);
            } else {
                pending = Action::Save;
                heading = L"同名预设已存在";
                details = L"是否用当前组合覆盖预设？\r\n\r\n" + wide(name) + L"\r\n\r\n覆盖不会改变外观的启停状态。";
                show();
            }
        } else if (id == psh2) {
            const auto row = SendDlgItemMessageW(hwnd, lst1, LB_GETCURSEL, 0, 0);
            if (row == LB_ERR) return;
            name = names.value[row];
            start(Action::Apply);
        } else if (id == psh3) {
            start(Action::Undo);
        } else if (id == IDOK && pending != Action::Load) {
            start(pending, true);
        }
    }
};

INT_PTR CALLBACK preset_dialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        auto* app = reinterpret_cast<PresetDialog*>(lparam);
        app->hwnd = hwnd;
        SendDlgItemMessageW(hwnd, edt1, EM_SETLIMITTEXT, 255, 0);
        app->start(Action::Load);
        return TRUE;
    }
    auto* app = reinterpret_cast<PresetDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!app) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (app->worker.joinable()) {
            app->closing = true;
            SetDlgItemTextW(hwnd, stc1, L"操作结束后关闭…");
        } else EndDialog(hwnd, 0);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        app->command(LOWORD(wparam), HIWORD(wparam));
        return TRUE;
    }
    if (message == finished && app->worker.joinable()) {
        app->worker.join();
        if (app->closing) EndDialog(hwnd, 0);
        else if (!fill_list(hwnd, app->names.value, app->name)) EndDialog(hwnd, -1);
        else app->show();
        return TRUE;
    }
    return FALSE;
}

} // namespace

std::string pick_comparison(HWND owner, const apmod::LibraryIndex& library, const apmod::IndexedMod& first) {
    ComparisonDialog app{library, first, {}};
    const auto row = DialogBoxParamW(GetModuleHandleW(nullptr), L"COMPAREDIALOG", owner, comparison_dialog,
                                     reinterpret_cast<LPARAM>(&app));
    if (row == -1) MessageBoxW(owner, L"无法打开对比预览。", L"apmod", MB_ICONERROR);
    return row > 0 && static_cast<size_t>(row) <= app.rows.size() ? app.rows[row - 1]->info.name : std::string{};
}

std::string pick_removed(HWND owner, const std::vector<std::string>& names) {
    const auto row = DialogBoxParamW(GetModuleHandleW(nullptr), L"TRASHDIALOG", owner, trash_dialog,
                                     reinterpret_cast<LPARAM>(&names));
    if (row == -1) MessageBoxW(owner, L"无法打开回收区。", L"apmod", MB_ICONERROR);
    return row > 0 && static_cast<size_t>(row) <= names.size() ? names[row - 1] : std::string{};
}

void inspect_integrity(HWND owner, const std::filesystem::path& root) {
    IntegrityDialog app;
    app.root = root;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), L"INTEGRITYDIALOG", owner, integrity_dialog,
                        reinterpret_cast<LPARAM>(&app)) == -1)
        MessageBoxW(owner, L"无法打开文件校验。", L"apmod", MB_ICONERROR);
}

void inspect_dx12(HWND owner) {
    LaunchDialog app;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), L"LAUNCHDIALOG", owner, launch_dialog,
                        reinterpret_cast<LPARAM>(&app)) == -1)
        MessageBoxW(owner, L"无法打开 DX12 启动与日志检查。", L"apmod", MB_ICONERROR);
}

bool manage_presets(HWND owner, const std::filesystem::path& root) {
    PresetDialog app;
    app.root = root;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), L"PRESETDIALOG", owner, preset_dialog,
                        reinterpret_cast<LPARAM>(&app)) == -1)
        MessageBoxW(owner, L"无法打开外观预设。", L"apmod", MB_ICONERROR);
    return app.refresh;
}

} // namespace manager
