#include "controls.hpp"

#include <windows.h>
#include <commctrl.h>
#include <dlgs.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace manager;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

namespace {

std::wstring control_text(HWND window, int id) {
    wchar_t value[1024]{};
    SendDlgItemMessageW(window, id, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(value));
    return value;
}

struct DialogControls {
    HWND window;
    HANDLE process;

    bool enabled(int id) const { return IsWindowEnabled(GetDlgItem(window, id)); }
    std::wstring text(int id) const { return control_text(window, id); }
    bool shows(const wchar_t* value) const { return text(edt2).find(value) != std::wstring::npos; }

    void wait() const {
        const auto limit = GetTickCount64() + 5000;
        while (text(stc1).find(L"正在") == 0) {
            CHECK(GetTickCount64() < limit && WaitForSingleObject(process, 10) == WAIT_TIMEOUT);
        }
        SendMessageW(window, WM_NULL, 0, 0);
    }

    void enter(const wchar_t* name) const {
        CHECK(enabled(edt1));
        CHECK(SendDlgItemMessageW(window, edt1, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(name)));
    }

    int count() const { return static_cast<int>(SendDlgItemMessageW(window, lst1, LB_GETCOUNT, 0, 0)); }

    void choose(int row) const {
        CHECK(SendDlgItemMessageW(window, lst1, LB_SETCURSEL, row, 0) == row);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(lst1, LBN_SELCHANGE), reinterpret_cast<LPARAM>(GetDlgItem(window, lst1)));
    }

    void click(int id, bool wait_for_result = true) const {
        CHECK(enabled(id));
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(window, id)));
        if (wait_for_result) wait();
    }

    void pick(int id, const fs::path& file = {}, bool wait_for_result = true) const {
        CHECK(enabled(id));
        auto command = std::async(std::launch::async, [this, id] {
            return SendMessageTimeoutW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED),
                                       reinterpret_cast<LPARAM>(GetDlgItem(window, id)), SMTO_BLOCK, 10000, nullptr);
        });
        HWND picker = nullptr;
        const auto limit = GetTickCount64() + 8000;
        do {
            CHECK(GetTickCount64() < limit && WaitForSingleObject(process, 20) == WAIT_TIMEOUT);
            picker = GetWindow(window, GW_ENABLEDPOPUP);
        } while (!picker || picker == window || !IsWindowVisible(picker));
        CHECK(GetWindow(picker, GW_OWNER) == window);
        try {
            wchar_t title[128]{};
            const auto expected = id == psh4 || id == psh5 ? L"预设" : !GetDlgItem(window, IDOK) ? L"文件校验清单" :
                                  id == psh1 ? L"Unity 程序" : L"Unity 日志";
            CHECK(GetWindowTextW(picker, title, 128) && std::wstring(title).find(expected) != std::wstring::npos);
            if (!file.empty()) {
                HWND edit = nullptr;
                do {
                    CHECK(GetTickCount64() < limit && WaitForSingleObject(process, 20) == WAIT_TIMEOUT);
                    EnumChildWindows(picker, [](HWND child, LPARAM result) -> BOOL {
                        wchar_t type[32]{};
                        if (!IsWindowVisible(child) || !GetClassNameW(child, type, 32) || lstrcmpW(type, L"Edit")) return TRUE;
                        const auto parent = GetParent(child);
                        if (!GetClassNameW(parent, type, 32) || lstrcmpW(type, L"ComboBox")) return TRUE;
                        const auto field = GetDlgCtrlID(child), combo = GetDlgCtrlID(parent);
                        if (!((field == 1001 && combo == 0) || (field == cmb13 && combo == cmb13))) return TRUE;
                        *reinterpret_cast<HWND*>(result) = child;
                        return FALSE;
                    }, reinterpret_cast<LPARAM>(&edit));
                } while (!edit);
                CHECK(SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(file.c_str())));
                wchar_t actual[1024]{};
                SendMessageW(edit, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(actual));
                CHECK(file.native() == actual);
            }
            CHECK(PostMessageW(picker, WM_COMMAND, file.empty() ? IDCANCEL : IDOK, 0));
            CHECK(command.get());
        } catch (...) {
            PostMessageW(picker, WM_CLOSE, 0, 0);
            throw;
        }
        if (wait_for_result) wait();
    }
};

struct App {
    PROCESS_INFORMATION process{};
    HWND window = nullptr;

    HWND get(Control id) const { return GetDlgItem(window, id); }
    std::wstring text(Control id) const { return control_text(window, id); }

    HWND find(const wchar_t* type) const {
        HWND candidate = nullptr;
        while ((candidate = FindWindowExW(nullptr, candidate, type, nullptr))) {
            DWORD pid = 0;
            GetWindowThreadProcessId(candidate, &pid);
            if (pid == process.dwProcessId) return candidate;
        }
        return nullptr;
    }

    void wait(Control ready = Browse) {
        const auto limit = GetTickCount64() + 10000;
        while (!window || !IsWindowEnabled(get(ready))) {
            CHECK(GetTickCount64() < limit && WaitForSingleObject(process.hProcess, 20) == WAIT_TIMEOUT);
            if (!window) window = find(L"ApmodManager");
        }
        SendMessageW(window, WM_NULL, 0, 0);
    }

    void open(const fs::path& root, const std::wstring& args) {
        wchar_t module[32768]{};
        CHECK(GetModuleFileNameW(nullptr, module, 32768));
        auto exe = fs::path(module).parent_path() / L"apmod_manager.exe";
        auto cmd = L"\"" + exe.wstring() + L"\" " + args;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
        CHECK(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, root.c_str(), &startup, &process));
        CHECK(WaitForInputIdle(process.hProcess, 10000) == 0);
        wait();
    }

    void click(Control id, bool wait_for_result = true) {
        CHECK(IsWindowEnabled(get(id)));
        // Hidden buttons do not generate click notifications from BM_CLICK.
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(get(id)));
        if (wait_for_result) wait();
    }

    void close_and_wait() {
        CHECK(PostMessageW(window, WM_CLOSE, 0, 0));
        CHECK(WaitForSingleObject(process.hProcess, 10000) == WAIT_OBJECT_0);
        DWORD code = 0;
        CHECK(GetExitCodeProcess(process.hProcess, &code) && code == 0);
        CHECK(!find(L"ApmodPreview"));
        window = nullptr;
    }

    template<typename Inspect>
    void dialog_action(Control id, int answer, Inspect inspect, bool wait_for_result = true) {
        CHECK(IsWindowEnabled(get(id)));
        auto command = std::async(std::launch::async, [this, id] {
            return SendMessageTimeoutW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED),
                                       reinterpret_cast<LPARAM>(get(id)), SMTO_BLOCK, 30000, nullptr);
        });
        HWND dialog = nullptr;
        const auto limit = GetTickCount64() + 8000;
        do {
            CHECK(GetTickCount64() < limit && WaitForSingleObject(process.hProcess, 20) == WAIT_TIMEOUT);
            dialog = GetWindow(window, GW_ENABLEDPOPUP);
        } while (!dialog || dialog == window || !IsWindowVisible(dialog) || !GetDlgItem(dialog, answer));
        CHECK(GetWindow(dialog, GW_OWNER) == window);
        try {
            inspect(dialog);
        } catch (...) {
            PostMessageW(dialog, WM_CLOSE, 0, 0);
            throw;
        }
        CHECK(PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(answer, BN_CLICKED),
                           reinterpret_cast<LPARAM>(GetDlgItem(dialog, answer))));
        CHECK(command.get());
        if (wait_for_result) wait();
    }

    template<typename Inspect>
    void presets(Inspect inspect) {
        dialog_action(Presets, IDCANCEL, [&](HWND dialog) {
            DialogControls controls{dialog, process.hProcess};
            controls.wait();
            inspect(controls);
        });
    }

    void respond(Control id, int answer, int row = 0) {
        dialog_action(id, answer, [&](HWND dialog) {
            if (id == Trash) CHECK(SendDlgItemMessageW(dialog, lst1, LB_SETCURSEL, row, 0) == row);
        });
    }

    void search(const wchar_t* term, int expected) const {
        SendMessageW(get(Search), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(term));
        CHECK(SendMessageW(get(Mods), LVM_GETITEMCOUNT, 0, 0) == expected);
    }

    void filter(int index) const {
        SendMessageW(get(Filter), CB_SETCURSEL, index, 0);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(Filter, CBN_SELCHANGE), reinterpret_cast<LPARAM>(get(Filter)));
    }

    ~App() {
        if (!process.hProcess) return;
        if (window) {
            auto popup = GetWindow(window, GW_ENABLEDPOPUP);
            if (popup && popup != window) PostMessageW(popup, WM_CLOSE, 0, 0);
            PostMessageW(window, WM_CLOSE, 0, 0);
        }
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
};

void exercise(const fs::path& root) {
    const auto mods = root / L"外观 库";
    const auto alternate = mods / L"DISABLED_备用";
    const auto broken = mods / L"DISABLED_Broken";
    const auto active = mods / L"Alpha";
    fs::create_directories(alternate);
    fs::create_directory(active);
    fs::create_directory(broken);
    for (const auto& folder : {alternate, active})
        std::ofstream(folder / "body.ini") << "[TextureOverrideBody]\nhash = 11111111\n";
    std::ofstream(broken / "mesh.ini") << "[Resource]\nfilename=missing.dds\n";
    std::ofstream(root / "catalog.txt") << u8"11111111 | 角色 A | Body | Character\n";
    {
        App empty;
        empty.open(root, L"");
        CHECK(!IsWindowEnabled(empty.get(Toggle)) && !IsWindowEnabled(empty.get(Install)));
        CHECK(!IsWindowEnabled(empty.get(Presets)) && !IsWindowEnabled(empty.get(Integrity)));
        CHECK(!IsWindowEnabled(empty.get(Preview)) && !IsWindowEnabled(empty.get(Compare)) && !IsWindowEnabled(empty.get(Warp)));
        CHECK(!IsWindowEnabled(empty.get(MoveToTrash)) && !IsWindowEnabled(empty.get(Trash)));
    }
    App app;
    app.open(root, L"\"外观 库\" --catalog catalog.txt");
    CHECK(IsWindowEnabled(app.get(Install)));
    app.search(L"角色 a", 2);
    app.search(L"未匹配", 0);
    CHECK(!IsWindowEnabled(app.get(Toggle)));
    app.search(L"备用", 1);
    app.click(Toggle);
    CHECK(fs::is_directory(alternate) && app.text(StatusLine).find(L"11111111") != std::wstring::npos);
    app.search(L"Broken", 1);
    CHECK(app.text(Details).find(L"missing.dds") != std::wstring::npos);
    app.click(Toggle);
    CHECK(fs::is_directory(broken) && app.text(StatusLine).find(L"missing.dds") != std::wstring::npos);
    app.search(L"", 3);
    app.filter(3);
    CHECK(app.text(Title) == L"Broken");
    app.filter(1);
    CHECK(app.text(Title) == L"Alpha");
    app.click(Toggle);
    CHECK(fs::is_directory(mods / L"DISABLED_Alpha") && !IsWindowEnabled(app.get(Toggle)));
    app.filter(2);
    app.search(L"备用", 1);
    app.click(Toggle);
    CHECK(fs::is_directory(mods / L"备用") && !fs::exists(alternate));
    app.filter(0);
    app.search(L"备用", 1);
    const auto saved = mods / L".apmod-trash" / L"备用";
    CHECK(!IsWindowEnabled(app.get(Trash)));
    fs::rename(mods / L"备用", alternate);
    app.respond(MoveToTrash, IDOK);
    CHECK(!fs::exists(saved) && fs::is_directory(alternate));
    CHECK(app.text(StatusLine).find(L"directory changed") != std::wstring::npos);
    app.search(L"备用", 1);
    app.click(Toggle);
    app.respond(MoveToTrash, IDCANCEL);
    CHECK(!fs::exists(saved) && fs::is_directory(mods / L"备用"));
    app.respond(MoveToTrash, IDOK);
    CHECK(fs::is_regular_file(saved / "body.ini") && !fs::exists(mods / L"备用"));
    CHECK(IsWindowEnabled(app.get(Trash)) && !IsWindowEnabled(app.get(MoveToTrash)));
    app.respond(Trash, IDCANCEL);
    CHECK(fs::exists(saved) && !fs::exists(alternate));
    fs::create_directory(alternate);
    app.respond(Trash, IDOK);
    CHECK(fs::exists(saved) && fs::is_empty(alternate));
    CHECK(app.text(StatusLine).find(L"already installed") != std::wstring::npos);
    fs::remove(alternate);
    app.search(L"Alpha", 1);
    app.respond(MoveToTrash, IDOK);
    CHECK(fs::is_directory(mods / L".apmod-trash" / L"Alpha"));
    app.respond(Trash, IDOK, 1);
    CHECK(fs::is_regular_file(alternate / "body.ini") && !fs::exists(saved));
    CHECK(app.text(Title) == L"备用" && app.text(Search).empty());
    app.respond(Trash, IDOK);
    CHECK(!IsWindowEnabled(app.get(Trash)) && fs::is_directory(mods / L"DISABLED_Alpha"));
    app.search(L"", 3);
    fs::create_directory(mods / L"New");
    app.click(Refresh);
    app.search(L"New", 1);
    fs::rename(mods, root / L"detached");
    app.click(Refresh);
    CHECK(!IsWindowEnabled(app.get(Toggle)) && !IsWindowEnabled(app.get(Install)));
    CHECK(SendMessageW(app.get(Mods), LVM_GETITEMCOUNT, 0, 0) == 0);
    fs::create_directory(mods);
    app.click(Refresh);
    CHECK(IsWindowEnabled(app.get(Install)) && !IsWindowEnabled(app.get(Toggle)));
    fs::create_directories(saved);
    std::ofstream(saved / "body.ini") << "[TextureOverrideBody]\nhash=12345678\n";
    app.click(Refresh);
    CHECK(IsWindowEnabled(app.get(Trash)) && !IsWindowEnabled(app.get(MoveToTrash)));
    app.respond(Trash, IDOK);
    CHECK(app.text(Title) == L"备用" && fs::exists(alternate / "body.ini"));
    CHECK(fs::remove(mods / ".apmod-trash"));
    std::ofstream(mods / ".apmod-trash") << "unrelated";
    app.click(Refresh);
    CHECK(!IsWindowEnabled(app.get(Trash)) && !IsWindowEnabled(app.get(MoveToTrash)));
    CHECK(IsWindowEnabled(app.get(Toggle)) && fs::is_regular_file(mods / ".apmod-trash"));
}

void exercise_presets(const fs::path& root) {
    const auto mods = root / L"组合 库";
    const auto alpha = mods / L"Alpha", disabled_alpha = mods / L"DISABLED_Alpha";
    const auto other = mods / L"备用", disabled_other = mods / L"DISABLED_备用";
    fs::create_directories(alpha);
    fs::create_directory(disabled_other);
    for (const auto& folder : {alpha, disabled_other})
        std::ofstream(folder / "body.ini") << "[TextureOverrideBody]\nhash=11111111\n";

    App app;
    app.open(root, L"\"组合 库\"");
    app.search(L"Alpha", 1);
    app.filter(1);
    const auto backup = root / L"备份 日常.apbak";
    app.presets([&](DialogControls d) {
        CHECK(!d.enabled(psh1) && !d.enabled(psh2) && !d.enabled(psh3) && !d.enabled(IDOK));
        CHECK(!d.enabled(psh4) && d.enabled(psh5));
        d.enter(L"   ");
        d.click(psh1);
        CHECK(d.shows(L"有效") && !d.enabled(psh2));
        d.enter(L"A/日常");
        d.click(psh1);
        CHECK(d.shows(L"invalid preset name") && !d.enabled(psh2));
        d.enter(L"A 日常");
        d.click(psh1);
        CHECK(d.text(stc1) == L"预设已保存" && d.shows(L"A 日常"));
        CHECK(d.enabled(psh4) && d.enabled(psh5));
        d.pick(psh4, backup);
        CHECK(d.text(stc1) == L"预设已备份" && fs::is_regular_file(backup));
        d.pick(psh5, backup);
        CHECK(d.text(stc1) == L"无需恢复" && d.shows(L"内容相同  A 日常") && !d.enabled(IDOK));
        d.click(psh2);
        CHECK(d.text(stc1) == L"无需切换" && !d.enabled(IDOK));
    });
    app.click(Toggle);
    app.filter(0);
    app.search(L"备用", 1);
    app.click(Toggle);
    CHECK(fs::is_directory(other) && fs::is_directory(disabled_alpha));
    app.presets([](DialogControls d) {
        d.enter(L"B 拍照");
        d.click(psh1);
        CHECK(SendDlgItemMessageW(d.window, lst1, LB_GETCOUNT, 0, 0) == 2);
        d.enter(L"A 日常");
        d.click(psh1);
        CHECK(d.enabled(IDOK) && d.text(IDOK) == L"确认覆盖");
    });
    app.presets([](DialogControls d) {
        d.choose(0);
        d.click(psh2);
        CHECK(d.enabled(IDOK) && d.shows(L"共 2 项变更"));
        CHECK(d.shows(L"备用  →  DISABLED_备用") && d.shows(L"DISABLED_Alpha  →  Alpha"));
        d.choose(1);
        CHECK(!d.enabled(IDOK));
        d.click(psh2);
        CHECK(!d.enabled(IDOK) && d.shows(L"B 拍照"));
        d.choose(0);
        d.click(psh2);
        d.enter(L"新名称");
        CHECK(!d.enabled(IDOK));
        d.click(psh2);
        CHECK(d.enabled(IDOK));
    });
    CHECK(fs::is_directory(other) && fs::is_directory(disabled_alpha));
    app.presets([&](DialogControls d) {
        d.click(psh2);
        fs::rename(other, disabled_other);
        d.click(IDOK);
        CHECK(d.shows(L"differ from preview") && !d.enabled(IDOK) && !d.enabled(psh3));
        CHECK(fs::is_directory(disabled_alpha) && !fs::exists(alpha));
        fs::rename(disabled_other, other);
        fs::create_directory(mods / "Extra");
        fs::copy_file(other / "body.ini", mods / "Extra/body.ini");
        d.click(psh2);
        CHECK(d.shows(L"hash conflict 11111111") && !d.enabled(IDOK));
        fs::rename(mods / "Extra", mods / "DISABLED_Extra");
        d.click(psh2);
        d.click(IDOK);
        CHECK(d.text(stc1) == L"已切换预设" && d.enabled(psh3) && !d.enabled(IDOK));
    });
    CHECK(fs::is_directory(alpha) && fs::is_directory(disabled_other));
    CHECK(app.text(Search) == L"备用" && app.text(Title) == L"备用" && app.text(Toggle) == L"启用外观");
    app.presets([&](DialogControls d) {
        d.click(psh3);
        CHECK(d.text(IDOK) == L"确认撤销" && d.shows(L"DISABLED_备用  →  备用"));
        std::ofstream(disabled_other / "bad.ini") << "[Resource]\nfilename=gone.dds\n";
        d.click(IDOK);
        CHECK(d.shows(L"gone.dds") && !d.enabled(IDOK) && d.enabled(psh3));
        CHECK(fs::is_directory(alpha) && fs::is_directory(disabled_other));
        CHECK(fs::remove(disabled_other / "bad.ini"));
        d.click(psh3);
        d.click(IDOK, false);
    });
    CHECK(fs::is_directory(other) && fs::is_directory(disabled_alpha));
    CHECK(app.text(Title) == L"备用" && app.text(Toggle) == L"禁用外观");
    app.presets([](DialogControls d) {
        CHECK(!d.enabled(psh3));
        d.enter(L"A 日常");
        d.click(psh1);
        CHECK(d.text(IDOK) == L"确认覆盖");
        d.click(IDOK);
        CHECK(!d.enabled(IDOK) && d.text(stc1) == L"预设已保存");
        d.click(psh2);
        CHECK(d.text(stc1) == L"无需切换" && d.shows(L"A 日常"));
    });

    app.presets([&](DialogControls d) {
        d.pick(psh4, backup);
        CHECK(d.text(stc1) == L"未备份" && d.shows(L"already exists"));
        d.pick(psh5, backup);
        CHECK(d.text(IDOK) == L"确认替换" && d.shows(L"替换同名  A 日常") && d.shows(L"保留本地  B 拍照"));
        d.click(IDOK);
        CHECK(d.text(stc1) == L"预设已恢复" && !d.enabled(IDOK));
        CHECK(SendDlgItemMessageW(d.window, lst1, LB_GETCOUNT, 0, 0) == 2);
        d.choose(0);
        d.click(psh2);
        CHECK(d.shows(L"共 2 项变更"));
    });
    CHECK(fs::is_directory(other) && fs::is_directory(disabled_alpha));
    const fs::directory_iterator state(root / L"预设/apmod");
    CHECK(state != fs::directory_iterator());
    const auto file = state->path();
    CHECK(file.extension() == L".presets");
    std::ofstream(file) << "invalid";
    const auto damaged = fs::path(file.wstring() + L".damaged");
    app.presets([&](DialogControls d) {
        CHECK(d.text(stc1) == L"预设不可用" && d.shows(L"cannot read preset file"));
        CHECK(!d.enabled(edt1) && !d.enabled(psh1) && !d.enabled(psh2) && !d.enabled(psh3) && !d.enabled(IDOK));
        CHECK(!d.enabled(psh4) && d.enabled(psh5));
        d.pick(psh5, backup);
        CHECK(d.text(IDOK) == L"确认修复" && d.shows(L".presets.damaged") && !fs::exists(damaged));
        d.pick(psh5);
        CHECK(d.text(stc1) == L"预设不可用" && !d.enabled(IDOK) && !d.enabled(edt1));
    });
    CHECK(fs::file_size(file) == 7 && !fs::exists(damaged) && IsWindowEnabled(app.get(Toggle)));
    app.presets([&](DialogControls d) {
        d.pick(psh5, backup);
        d.click(IDOK, false);
    });
    CHECK(fs::file_size(damaged) == 7 && fs::is_directory(other) && fs::is_directory(disabled_alpha));
    app.presets([](DialogControls d) {
        CHECK(d.enabled(edt1) && d.enabled(psh4) && SendDlgItemMessageW(d.window, lst1, LB_GETCOUNT, 0, 0) == 1);
    });
}

void exercise_integrity(const fs::path& root) {
    const auto mods = root / L"校验 库";
    const auto active = mods / L"日常", inactive = mods / L"DISABLED_备用";
    const auto baseline = root / L"原始 文件.apcheck";
    fs::create_directories(active);
    fs::create_directory(inactive);
    fs::create_directories(mods / L".apmod-trash/旧版");
    std::ofstream(mods / L".apmod-trash/旧版/file") << "ignored";
    std::ofstream(active / "body.ini") << "[TextureOverrideBody]\nhash=11111111\n";
    std::ofstream(inactive / L"旧文件.bin") << "old";
    App app;
    app.open(root, L"\"校验 库\"");
    app.search(L"日常", 1);
    app.dialog_action(Integrity, IDCANCEL, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        CHECK(d.enabled(psh1) && d.enabled(psh2) && d.shows(L"已禁用"));
        d.pick(psh1);
        CHECK(!fs::exists(baseline) && d.shows(L"已禁用"));
        d.pick(psh1, baseline);
        CHECK(d.text(stc1) == L"清单已保存" && d.shows(L"2 个文件") && fs::is_regular_file(baseline));
        d.pick(psh1, baseline);
        CHECK(d.text(stc1) == L"未保存清单" && d.shows(L"already exists"));
        const auto inside = mods / L"库内.apcheck";
        d.pick(psh1, inside);
        CHECK(d.shows(L"outside mods_dir") && !fs::exists(inside));
    });
    CHECK(app.text(Search) == L"日常" && app.text(Title) == L"日常");
    app.click(Toggle);
    const auto disabled = mods / L"DISABLED_日常";
    CHECK(fs::is_directory(disabled));
    app.dialog_action(Integrity, IDCANCEL, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        d.pick(psh2, baseline);
        CHECK(d.text(stc1) == L"与清单一致" && d.shows(L"当前 2 个文件"));
        std::ofstream(disabled / "body.ini", std::ios::app) << ";changed";
        fs::rename(inactive / L"旧文件.bin", inactive / L"新文件.bin");
        d.pick(psh2, baseline);
        CHECK(d.text(stc1) == L"发现文件差异" && d.shows(L"新增 1，修改 1，缺失 1"));
        CHECK(d.shows(L"新增    备用/新文件.bin") && d.shows(L"缺失    备用/旧文件.bin"));
        CHECK(d.shows(L"修改    日常/body.ini") && !d.shows(L"DISABLED_"));
        d.pick(psh2);
        CHECK(d.text(stc1) == L"发现文件差异");
        std::ofstream(baseline, std::ios::app) << 'x';
        d.pick(psh2, baseline);
        CHECK(d.text(stc1) == L"未能完成校验" && d.shows(L"checksum mismatch") && !d.shows(L"新文件.bin"));
    });
    CHECK(fs::is_directory(disabled) && fs::exists(inactive / L"新文件.bin"));
    fs::rename(mods, root / L"detached integrity");
    app.click(Refresh);
    CHECK(!IsWindowEnabled(app.get(Integrity)));
    fs::create_directory(mods);
    app.click(Refresh);
    app.dialog_action(Integrity, IDCANCEL, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        const auto empty = root / L"空库.apcheck";
        d.pick(psh1, empty);
        CHECK(d.shows(L"0 个文件") && fs::is_regular_file(empty));
        d.pick(psh2, empty);
        CHECK(d.text(stc1) == L"与清单一致" && d.shows(L"当前 0 个文件"));
        fs::create_directory(active);
        const auto large = active / "large.bin";
        std::ofstream(large) << 'x';
        fs::resize_file(large, 64 * 1024 * 1024);
        d.pick(psh2, empty, false);
    });
    app.click(Refresh);
    CHECK(IsWindowEnabled(app.get(Integrity)) && fs::is_regular_file(active / "large.bin"));
}

void exercise_launch(const fs::path& root) {
    const auto folder = root / L"游戏 & 演示";
    const auto exe = folder / L"程序 A.exe";
    const auto offline = folder / L"旧日志 Player.log";
    const auto logs = root / L"缓存" / L"apmod" / L"launches";
    fs::create_directory(folder);
    wchar_t module[32768]{};
    CHECK(GetModuleFileNameW(nullptr, module, 32768));
    fs::copy_file(fs::path(module).parent_path() / L"test_launch.exe", exe);
    std::ofstream(offline) << "Direct3D:\nVersion: Direct3D 12\n";
    {
        App empty;
        empty.open(root, L"");
        empty.dialog_action(Launch, IDCANCEL, [&](HWND window) {
            DialogControls d{window, empty.process.hProcess};
            CHECK(d.enabled(psh1) && d.enabled(psh2) && !d.enabled(IDOK));
            d.pick(psh1, exe);
            CHECK(d.shows(L"UnityPlayer.dll") && !d.enabled(IDOK));
            d.pick(psh2, offline);
            CHECK(d.text(stc1) == L"离线日志：已确认 DX12" && d.shows(L"第 2 行") && d.shows(L"无法确认是否"));
            d.pick(psh2);
            CHECK(d.shows(L"第 2 行") && !d.enabled(IDOK));
            std::ofstream(offline, std::ios::app) << "GfxDevice: creating device client\n";
            d.pick(psh2, offline);
            CHECK(d.text(stc1) == L"离线日志：未能确认图形后端" && !d.shows(L"第 2 行"));
        });
    }
    fs::create_directory(folder / L"程序 A_Data");
    std::ofstream(folder / L"UnityPlayer.dll") << "fixture";
    const auto event_name = L"Local\\apmod_done_" + root.filename().wstring();
    const auto done = CreateEventW(nullptr, TRUE, FALSE, event_name.c_str());
    CHECK(done && SetEnvironmentVariableW(L"APMOD_TEST_DONE", event_name.c_str()));
    const auto active = root / L"启动库/外观";
    fs::create_directories(active);
    std::ofstream(active / L"mod.ini") << "[TextureOverrideBody]\nhash=11111111\n";
    App app;
    app.open(root, L"启动库");
    app.search(L"外观", 1);
    const auto status = app.text(StatusLine);
    app.dialog_action(Launch, IDCANCEL, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        d.pick(psh1, exe);
        CHECK(d.enabled(IDOK) && d.shows(exe.filename().c_str()) && d.shows(L"-force-d3d12") && !fs::exists(logs));
        d.pick(psh1);
        CHECK(!d.enabled(IDOK) && !d.shows(exe.filename().c_str()));
        d.pick(psh1, exe);
        d.pick(psh2, offline);
        CHECK(!d.enabled(IDOK) && d.text(stc1) == L"离线日志：未能确认图形后端");
        d.pick(psh1, exe);
        fs::last_write_time(exe, fs::last_write_time(exe) - std::chrono::seconds(5));
        d.click(IDOK);
        CHECK(!d.enabled(IDOK) && d.shows(L"程序已更改") && !fs::exists(logs));
        d.pick(psh1, exe);
        const auto previous = folder / L"旧版.exe";
        fs::rename(exe, previous);
        fs::copy_file(previous, exe);
        fs::last_write_time(exe, fs::last_write_time(previous));
        CHECK(fs::last_write_time(exe) == fs::last_write_time(previous));
        d.click(IDOK);
        CHECK(!d.enabled(IDOK) && d.shows(L"程序已更改") && !fs::exists(logs));
        d.pick(psh1, exe);
        fs::rename(folder / L"UnityPlayer.dll", folder / L"UnityPlayer.tmp");
        d.click(IDOK);
        CHECK(!d.enabled(IDOK) && d.shows(L"UnityPlayer.dll") && !fs::exists(logs));
        fs::rename(folder / L"UnityPlayer.tmp", folder / L"UnityPlayer.dll");
        d.pick(psh1, exe);
    });
    CHECK(!fs::exists(logs));
    for (const std::string mode : {"success", "fallback", "exit", "silent"}) {
        std::ofstream(folder / L"mode") << mode;
        CHECK(ResetEvent(done));
        HANDLE process = nullptr;
        app.dialog_action(Launch, IDCANCEL, [&](HWND window) {
            DialogControls d{window, app.process.hProcess};
            d.pick(psh1, exe);
            CHECK(d.enabled(IDOK));
            d.click(IDOK, false);
            CHECK(!d.enabled(IDOK));
            if (mode == "silent") {
                const auto limit = GetTickCount64() + 5000;
                while (!d.shows(L"进程 ID：")) {
                    CHECK(GetTickCount64() < limit && WaitForSingleObject(app.process.hProcess, 20) == WAIT_TIMEOUT);
                }
                CHECK(!d.enabled(psh1) && !d.enabled(psh2) && d.text(IDCANCEL) == L"停止检查并关闭");
                CHECK(d.text(stc1).find(L"正在核对") == 0);
            } else {
                d.wait();
                CHECK(d.enabled(psh1) && d.enabled(psh2) && !d.enabled(IDOK));
                if (mode == "success") CHECK(d.text(stc1) == L"本次启动：已确认 DX12" && d.shows(L"第 3 行"));
                if (mode == "fallback") CHECK(d.text(stc1) == L"本次启动：使用 DX11，未启用 DX12" && d.shows(L"第 5 行"));
                if (mode == "exit") CHECK(d.text(stc1) == L"本次启动：未能确认图形后端" && d.shows(L"exit code 27"));
            }
            CHECK(d.shows(exe.filename().c_str()) && d.shows(logs.c_str()) && d.shows(L"Player.log"));
            if (mode != "exit") {
                const auto text = d.text(edt2);
                const std::wstring key = L"进程 ID：";
                CHECK(text.find(key) != std::wstring::npos);
                const auto pid = std::stoul(text.substr(text.find(key) + key.size()));
                process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                CHECK(process);
            }
        });
        if (process) {
            CHECK(WaitForSingleObject(process, 0) == WAIT_TIMEOUT);
            CHECK(SetEvent(done) && WaitForSingleObject(process, 5000) == WAIT_OBJECT_0);
            DWORD code = 0;
            CHECK(GetExitCodeProcess(process, &code) && code == 0);
            CloseHandle(process);
        }
        CHECK(app.text(StatusLine) == status && app.text(Search) == L"外观" && app.text(Title) == L"外观");
    }
    CloseHandle(done);
    CHECK(std::distance(fs::directory_iterator(logs), fs::directory_iterator{}) == 4);
    CHECK(fs::is_regular_file(active / L"mod.ini"));
}

void exercise_comparison(const fs::path& root, const fs::path& first) {
    const auto second = first.parent_path() / L"Variant B";
    const auto duplicate = first.parent_path() / L"DISABLED_Variant B";
    fs::copy(first, second, fs::copy_options::recursive);
    fs::copy(first, duplicate, fs::copy_options::recursive);
    std::ofstream(second / "model.ini", std::ios::app) << "[TextureOverrideBody]\nhash=22222222\n";
    std::ofstream(root / "compare.txt") << u8"22222222 | 角色 B | Body | Character\n";
    App app;
    app.open(root, L"单套外观 --catalog compare.txt");
    app.filter(2);
    app.search(L"静态 a", 1);
    CHECK(IsWindowEnabled(app.get(Compare)));
    SendMessageW(app.get(Warp), BM_SETCHECK, BST_CHECKED, 0);
    const auto status = app.text(StatusLine);
    app.dialog_action(Compare, IDCANCEL, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        CHECK(d.count() == 2 && d.text(stc1).find(L"静态 A") != std::wstring::npos);
        CHECK(d.text(stc1).find(L"已禁用") != std::wstring::npos);
        d.enter(L"静态");
        CHECK(!d.count() && !d.enabled(IDOK) && d.text(stc2).find(L"没有匹配") != std::wstring::npos);
        d.enter(L"variant b");
        CHECK(d.count() == 2 && d.enabled(IDOK));
        d.enter(L"disabled_variant");
        CHECK(d.count() == 1);
        d.enter(L"角色 b");
        CHECK(d.count() == 1 && d.text(stc2).find(L"空格") != std::wstring::npos);
    });
    CHECK(!app.find(L"ApmodPreview") && app.text(StatusLine) == status);
    CHECK(app.text(Search) == L"静态 a" && app.text(Title) == L"静态 A");
    CHECK(SendMessageW(app.get(Filter), CB_GETCURSEL, 0, 0) == 2);
    app.dialog_action(Compare, IDOK, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        d.enter(L"角色 B");
        CHECK(d.count() == 1 && d.enabled(IDOK));
        fs::rename(second, root / "moved");
    });
    CHECK(!app.find(L"ApmodPreview") && app.text(StatusLine).find(L"directory changed: Variant B") != std::wstring::npos);
    fs::rename(root / "moved", second);
    std::ofstream(second / "body.dds") << "broken";
    app.dialog_action(Compare, IDOK, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        d.choose(1);
    });
    CHECK(!app.find(L"ApmodPreview") && app.text(StatusLine).find(L"Truncated DDS") != std::wstring::npos);
    CHECK(IsWindowEnabled(app.get(Preview)) && IsWindowEnabled(app.get(Compare)) && IsWindowEnabled(app.get(Warp)));
    std::ofstream(second / "body.dds", std::ios::binary) << std::ifstream(first / "body.dds", std::ios::binary).rdbuf();
    app.dialog_action(Compare, IDOK, [&](HWND window) {
        DialogControls d{window, app.process.hProcess};
        d.enter(L"角色 B");
    });
    auto view = app.find(L"ApmodPreview");
    CHECK(view && !IsWindowEnabled(app.get(Preview)) && !IsWindowEnabled(app.get(Compare)) && !IsWindowEnabled(app.get(Warp)));
    CHECK(app.text(Compare) == L"对比中" && app.text(StatusLine).find(L"空格切换") != std::wstring::npos &&
          app.text(StatusLine).find(L"F5 重载") != std::wstring::npos);
    auto expect_slot = [&](const wchar_t* slot, const wchar_t* notice = L"") {
        const auto limit = GetTickCount64() + 5000;
        std::wstring title;
        for (;;) {
            wchar_t text[256]{};
            CHECK(GetWindowTextW(view, text, 256));
            title = text;
            if (title.find(slot) != std::wstring::npos && (!*notice || title.find(notice) != std::wstring::npos)) break;
            CHECK(GetTickCount64() < limit && WaitForSingleObject(app.process.hProcess, 10) == WAIT_TIMEOUT);
        }
        CHECK(title.find(L"WARP") != std::wstring::npos && title.find(L"切换") != std::wstring::npos &&
              title.find(L"F5 重载") != std::wstring::npos);
        CHECK(title.find(L"暂停") == std::wstring::npos);
    };
    expect_slot(L"[1] 静态 A");
    CHECK(PostMessageW(view, WM_KEYDOWN, '2', 0));
    expect_slot(L"[2] Variant B");
    CHECK(PostMessageW(view, WM_KEYDOWN, VK_SPACE, 0));
    expect_slot(L"[1] 静态 A");
    app.search(L"未匹配", 0);
    app.search(L"静态 a", 1);
    app.click(Refresh);
    CHECK(IsWindowEnabled(app.get(Toggle)) && !IsWindowEnabled(app.get(Compare)));
    fs::rename(second, root / "moved");
    CHECK(PostMessageW(view, WM_KEYDOWN, VK_F5, 0));
    expect_slot(L"[1] 静态 A", L"重载失败");
    CHECK(PostMessageW(view, WM_KEYDOWN, VK_SPACE, 0));
    expect_slot(L"[2] Variant B", L"重载失败");
    CHECK(PostMessageW(view, WM_KEYDOWN, '1', 0));
    expect_slot(L"[1] 静态 A", L"重载失败");
    fs::rename(root / "moved", second);
    CHECK(PostMessageW(view, WM_KEYDOWN, VK_F5, 0));
    expect_slot(L"[1] 静态 A", L"已重载");
    CHECK(PostMessageW(view, WM_KEYDOWN, VK_SPACE, 0));
    expect_slot(L"[2] Variant B", L"已重载");
    CHECK(PostMessageW(view, WM_KEYDOWN, '1', 0));
    expect_slot(L"[1] 静态 A", L"已重载");
    CHECK(PostMessageW(view, WM_KEYDOWN, VK_ESCAPE, 0));
    app.wait(Compare);
    CHECK(!app.find(L"ApmodPreview") && app.text(Compare) == L"对比预览" && app.text(Title) == L"静态 A");
    CHECK(fs::is_directory(first) && fs::is_directory(second) && fs::is_directory(duplicate));
    app.click(Preview);
    CHECK(app.find(L"ApmodPreview") && !IsWindowEnabled(app.get(Compare)));
    CHECK(app.text(StatusLine).find(L"切换") == std::wstring::npos);
    CHECK(PostMessageW(app.find(L"ApmodPreview"), WM_CLOSE, 0, 0));
    app.wait(Compare);
    app.respond(Compare, IDOK);
    CHECK(app.find(L"ApmodPreview"));
    app.close_and_wait();

    App loading;
    loading.open(root, L"单套外观");
    loading.search(L"静态", 1);
    SendMessageW(loading.get(Warp), BM_SETCHECK, BST_CHECKED, 0);
    loading.dialog_action(Compare, IDOK, [](HWND) {}, false);
    CHECK(!IsWindowEnabled(loading.get(Compare)));
    loading.close_and_wait();
}

void exercise_preview(const fs::path& root) {
    const auto model = root / L"单套外观/DISABLED_静态 A";
    fs::create_directories(model);
    std::ofstream(model / "model.ini") << "[ResourceMesh]\nfilename=body.obj\n[ResourceDiffuse]\nfilename=body.dds\n";
    std::ofstream(model / "body.obj") << "v -1 -1 0\nv 1 -1 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nf 1/1 2/2 3/3\n";
    App app;
    app.open(root, L"单套外观");
    CHECK(IsWindowEnabled(app.get(Preview)) && IsWindowEnabled(app.get(Warp)) && !IsWindowEnabled(app.get(Compare)));
    SendMessageW(app.get(Warp), BM_SETCHECK, BST_CHECKED, 0);
    const auto library_status = app.text(StatusLine);
    const auto moved = model.parent_path() / L"静态 A";
    fs::rename(model, moved);
    app.click(Preview);
    CHECK(app.text(StatusLine).find(L"directory changed") != std::wstring::npos && !app.find(L"ApmodPreview"));
    fs::rename(moved, model);
    app.click(Preview);
    CHECK(app.text(StatusLine).find(L"body.dds") != std::wstring::npos && !app.find(L"ApmodPreview"));
    std::ofstream(model / "body.dds") << "broken";
    app.click(Preview);
    CHECK(app.text(StatusLine).find(L"Truncated DDS") != std::wstring::npos && IsWindowEnabled(app.get(Toggle)));
    std::string dds(136, '\0');
    dds.replace(0, 4, "DDS ");
    dds[4] = 124;
    dds[12] = dds[16] = 4;
    dds[76] = 32;
    dds[80] = 4;
    dds.replace(84, 4, "DXT1");
    std::ofstream(model / "body.dds", std::ios::binary) << dds;
    app.click(Preview);
    auto window = app.find(L"ApmodPreview");
    CHECK(window && !IsWindowEnabled(app.get(Preview)) && !IsWindowEnabled(app.get(Warp)));
    wchar_t title[256]{};
    CHECK(GetWindowTextW(window, title, 256));
    CHECK(std::wstring(title).find(L"静态 A") != std::wstring::npos && std::wstring(title).find(L"WARP") != std::wstring::npos);
    CHECK(std::wstring(title).find(L"F5 重载") != std::wstring::npos);
    CHECK(std::wstring(title).find(L"切换") == std::wstring::npos && std::wstring(title).find(L"暂停") == std::wstring::npos);
    CHECK(app.text(StatusLine).find(L"F5 重载") != std::wstring::npos &&
          app.text(StatusLine).find(L"Esc") != std::wstring::npos && app.text(StatusLine).find(L"暂停") == std::wstring::npos);
    auto wait_title = [&](const wchar_t* marker) {
        const auto limit = GetTickCount64() + 5000;
        for (;;) {
            wchar_t text[256]{};
            CHECK(GetWindowTextW(window, text, 256));
            if (std::wstring(text).find(marker) != std::wstring::npos) return;
            CHECK(GetTickCount64() < limit && WaitForSingleObject(app.process.hProcess, 10) == WAIT_TIMEOUT);
        }
    };
    std::ofstream(model / "body.dds") << "broken";
    CHECK(PostMessageW(window, WM_KEYDOWN, VK_F5, 0));
    wait_title(L"重载失败");
    std::ofstream(model / "body.dds", std::ios::binary) << dds;
    CHECK(PostMessageW(window, WM_KEYDOWN, VK_F5, 0));
    wait_title(L"已重载");
    const WPARAM keys[]{'2', VK_SPACE, VK_LEFT, 'R', VK_ESCAPE};
    for (auto key : keys) CHECK(PostMessageW(window, WM_KEYDOWN, key, 0));
    app.wait(Preview);
    CHECK(!app.find(L"ApmodPreview") && app.text(StatusLine) == library_status);
    CHECK(fs::is_directory(model) && fs::file_size(model / "body.dds") == dds.size());
    app.click(Preview);
    window = app.find(L"ApmodPreview");
    CHECK(window);
    app.search(L"不存在", 0);
    app.search(L"静态", 1);
    app.click(Refresh);
    CHECK(IsWindowEnabled(app.get(Toggle)) && !IsWindowEnabled(app.get(Preview)) && IsWindow(window));
    app.close_and_wait();

    App loading;
    loading.open(root, L"单套外观");
    SendMessageW(loading.get(Warp), BM_SETCHECK, BST_CHECKED, 0);
    loading.click(Preview, false);
    loading.close_and_wait();
    exercise_comparison(root, model);
}

} // namespace

int main() {
    const auto root = fs::temp_directory_path() / (L"apmod_window_" + std::to_wstring(GetCurrentProcessId()) +
                                                   L"_" + std::to_wstring(GetTickCount64()));
    if (!fs::create_directory(root)) return 1;
    try {
        CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", (root / L"缓存").c_str()));
        CHECK(SetEnvironmentVariableW(L"APPDATA", (root / L"预设").c_str()));
        exercise(root);
        exercise_presets(root);
        exercise_integrity(root);
        exercise_launch(root);
        exercise_preview(root);
        fs::remove_all(root);
    } catch (const std::exception& e) {
        std::cerr << "Window test failed: " << e.what() << "; test data: " << root.u8string() << '\n';
        return 1;
    }
    std::cout << "Manager search, filters, checked toggles, trash, restore, refresh, presets, integrity, Unity launch, log checks, single and dual DX12 previews passed.\n";
    return 0;
}
