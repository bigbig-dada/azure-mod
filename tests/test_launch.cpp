#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

namespace {

const std::string dx12 = "Direct3D:\r\nVersion: Direct3D 12.0 [level 11.1]\r\n";
const std::string dx11 = "Direct3D:\nVersion: Direct3D 11.0 [level 12.1]\n";

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    CHECK(in);
    return {std::istreambuf_iterator<char>(in), {}};
}

int player(int argc, wchar_t** argv) {
    CHECK(argc == 4 && std::wstring(argv[1]) == L"-force-d3d12" && std::wstring(argv[2]) == L"-logFile");
    const fs::path log(argv[3]);
    CHECK(log.is_absolute() && !fs::exists(log) && log.filename() == L"Player.log");
    CHECK(fs::equivalent(fs::path(argv[0]).parent_path(), fs::current_path()));
    wchar_t name[128]{};
    CHECK(GetEnvironmentVariableW(L"APMOD_TEST_DONE", name, 128));
    const auto done = OpenEventW(SYNCHRONIZE, FALSE, name);
    CHECK(done);
    const auto mode = read(L"mode");
    if (mode == "exit") {
        std::ofstream(log, std::ios::binary) << dx12;
        return 27;
    }
    if (mode != "silent") {
        std::ofstream out(log, std::ios::binary);
        if (mode == "fallback") {
            out << dx12 << std::flush;
            CHECK(WaitForSingleObject(done, 250) == WAIT_TIMEOUT);
            out << "GfxDevice: creating device client\n" << dx11;
        } else {
            out << "Initialize engine version: 6000.0\nDirect3D:\nVersion: Direct3D 12" << std::flush;
            if (mode == "success") {
                CHECK(WaitForSingleObject(done, 100) == WAIT_TIMEOUT);
                out << ".0 [level 11.1]\n";
            }
        }
        CHECK(out);
    }
    CHECK(WaitForSingleObject(done, 15000) == WAIT_OBJECT_0);
    CloseHandle(done);
    return 0;
}

void exercise(const fs::path& root) {
    wchar_t module[32768]{};
    CHECK(GetModuleFileNameW(nullptr, module, 32768));
    const auto cli = fs::path(module).parent_path() / L"apmod.exe";
    const auto local = root / L"本地 数据";
    const auto folder = root / L"客户端 & 测试";
    fs::create_directory(folder);
    fs::copy_file(module, folder / L"程序 A.exe");
    std::ofstream(folder / L"Player.log", std::ios::binary) << dx12;
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", local.c_str()));
    const auto name = L"Local\\apmod_done_" + root.filename().wstring();
    const auto done = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
    CHECK(done && SetEnvironmentVariableW(L"APMOD_TEST_DONE", name.c_str()));
    std::set<fs::path> sessions;
    auto run = [&](const char* mode, const wchar_t* flags, DWORD expected, const char* match) {
        std::ofstream(folder / L"mode") << mode;
        CHECK(ResetEvent(done));
        const auto output = root / L"cli.txt";
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        auto file = CreateFileW(output.c_str(), GENERIC_WRITE, 0, &security, CREATE_ALWAYS, 0, nullptr);
        CHECK(file != INVALID_HANDLE_VALUE);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = startup.hStdError = file;
        PROCESS_INFORMATION proc{};
        auto args = L"\"" + cli.wstring() + L"\" \"客户端 & 测试\\程序 A.exe\" launch-dx12 " + flags;
        CHECK(CreateProcessW(cli.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             root.c_str(), &startup, &proc));
        CloseHandle(file);
        CloseHandle(proc.hThread);
        CHECK(WaitForSingleObject(proc.hProcess, 10000) == WAIT_OBJECT_0);
        DWORD code = 0;
        CHECK(GetExitCodeProcess(proc.hProcess, &code));
        CloseHandle(proc.hProcess);
        const auto text = read(output);
        if (*mode || code != expected) std::cout << mode << " (" << code << "): " << text;
        CHECK(code == expected && text.find(match) != std::string::npos);
        if (!*mode) {
            CHECK(text.find("Launched:") == std::string::npos && !fs::exists(local));
            return;
        }
        const std::string prefix = "Launched: pid=";
        CHECK(text.find(prefix) == 0);
        const auto pid = std::stoul(text.substr(prefix.size()));
        const auto offset = text.find(" log=");
        CHECK(offset != std::string::npos);
        const auto log = fs::u8path(text.substr(offset + 5, text.find_first_of("\r\n") - offset - 5));
        CHECK(log.parent_path().parent_path() == local / L"apmod" / L"launches");
        CHECK(sessions.insert(log).second);
        CHECK(fs::exists(log) == (std::string(mode) != "silent"));
        if (expected != 0) CHECK(text.find("backend=D3D12") == std::string::npos);
        if (std::string(mode) != "exit") {
            const auto child = OpenProcess(SYNCHRONIZE, FALSE, pid);
            CHECK(child && WaitForSingleObject(child, 0) == WAIT_TIMEOUT);
            CHECK(SetEvent(done) && WaitForSingleObject(child, 5000) == WAIT_OBJECT_0);
            CloseHandle(child);
        }
    };
    run("", L"", 1, "UnityPlayer.dll");
    fs::create_directory(folder / L"程序 A_Data");
    std::ofstream(folder / L"UnityPlayer.dll") << "fixture";
    run("", L"--timeout 0", 2, "Usage:");
    run("", L"--other", 2, "Usage:");
    run("success", L"", 0, "backend=D3D12 line=3");
    run("fallback", L"--timeout 5", 1, "backend=D3D11 line=5");
    run("exit", L"--timeout 5", 1, "exit code 27");
    run("partial", L"--timeout 1", 1, "incomplete Unity session log");
    run("silent", L"--timeout 1", 1, "timed out");
    CHECK(read(folder / L"Player.log") == dx12);
    CloseHandle(done);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc > 1) return player(argc, argv);
        const auto root = fs::temp_directory_path() / (L"apmod_launch_" + std::to_wstring(GetCurrentProcessId()) +
                                                       L"_" + std::to_wstring(GetTickCount64()));
        CHECK(fs::create_directory(root));
        exercise(root);
        fs::remove_all(root);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Launch test failed: " << e.what() << '\n';
        return 1;
    }
}
