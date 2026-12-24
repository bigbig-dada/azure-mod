#include "apmod/unity_launch.hpp"
#include "app_paths.hpp"
#include "mod_files.hpp"
#include "text_util.hpp"

#include <windows.h>

namespace fs = std::filesystem;

namespace apmod {

void UnityLaunch::CloseProcess::operator()(void* handle) const {
    CloseHandle(handle);
}

Result<fs::path> resolve_unity_player(const fs::path& executable) {
    std::error_code ec;
    const auto absolute = fs::absolute(executable, ec);
    if (ec || absolute.root_name().native().size() != 2 || GetDriveTypeW(absolute.root_path().c_str()) == DRIVE_REMOTE ||
        detail::to_lower_ascii(executable.extension().u8string()) != ".exe" ||
        !fs::is_regular_file(executable, ec) || detail::is_link(executable, ec) || ec)
        return {false, {}, "select a local Unity player .exe file"};
    const auto exe = detail::existing_path(executable, ec);
    if (ec || exe.root_name().native().size() != 2 || GetDriveTypeW(exe.root_path().c_str()) == DRIVE_REMOTE)
        return {false, {}, "cannot resolve a local player path"};
    const auto folder = exe.parent_path();
    if (!fs::is_regular_file(folder / L"UnityPlayer.dll", ec) ||
        !fs::is_directory(folder / (exe.stem().wstring() + L"_Data"), ec))
        return {false, {}, "expected UnityPlayer.dll and a matching <player>_Data folder beside the executable"};

    return {true, exe, {}};
}

Result<UnityLaunch> launch_dx12(const fs::path& executable) {
    const auto resolved = resolve_unity_player(executable);
    if (!resolved.ok) return {false, {}, resolved.error};
    const auto& exe = resolved.value;
    const auto folder = exe.parent_path();
    std::error_code ec;
    const auto local = detail::env_path("LOCALAPPDATA");
    if (!local.is_absolute()) return {false, {}, "missing or invalid LOCALAPPDATA"};
    const auto logs = local / L"apmod" / L"launches";
    fs::create_directories(logs, ec);
    if (ec) return {false, {}, "cannot create Unity log directory: " + logs.u8string()};
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    const auto session = logs / (std::to_wstring(stamp) + L"-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(session, ec))
        return {false, {}, "cannot reserve a new Unity log directory: " + session.u8string()};

    UnityLaunch launch;
    launch.log = session / L"Player.log";
    auto command = L"\"" + exe.wstring() + L"\" -force-d3d12 -logFile \"" + launch.log.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    // Sharing the parent console can keep redirected CLI output open for the player's lifetime.
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                        folder.c_str(), &startup, &child)) {
        const auto code = GetLastError();
        fs::remove(session, ec);
        return {false, {}, "cannot start Unity player (Windows error " + std::to_string(code) + ")"};
    }
    CloseHandle(child.hThread);
    launch.process.reset(child.hProcess);
    launch.pid = child.dwProcessId;
    return {true, std::move(launch), {}};
}

Result<Direct3DVersion> wait_for_direct3d(const UnityLaunch& launch, std::chrono::seconds timeout,
                                         const std::atomic_bool* stop) {
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + timeout;
    auto since = steady_clock::now();
    Direct3DVersion candidate;
    std::string reason = "no session log";
    while (steady_clock::now() < deadline) {
        std::error_code ec;
        if (detail::is_link(launch.log, ec)) return {false, {}, "unexpected link at Unity log path"};
        auto result = detect_direct3d(launch.log, LogMode::Live, stop);
        if (stop && *stop) return {false, {}, "log check cancelled"};
        const auto now = steady_clock::now();
        if (!result.ok) {
            candidate = {};
            reason = result.error;
        } else if (candidate.major != result.value.major || candidate.line != result.value.line) {
            // Unity may immediately retry device creation with a different backend.
            candidate = result.value;
            since = now;
            reason = "graphics device not yet stable";
        }
        const bool ready = result.ok && now - since >= milliseconds(400);
        const auto remaining = duration_cast<milliseconds>(deadline - now).count();
        if (remaining <= 0) break;
        const DWORD wait = ready ? 0 : static_cast<DWORD>(remaining < 200 ? remaining : 200);
        const auto state = WaitForSingleObject(launch.process.get(), wait);
        if (state == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(launch.process.get(), &code);
            return {false, {}, "Unity player exited before verification (exit code " + std::to_string(code) + ")"};
        }
        if (state != WAIT_TIMEOUT) return {false, {}, "cannot monitor Unity player"};
        if (ready) return result;
    }
    return {false, {}, "timed out waiting for this launch: " + reason};
}

} // namespace apmod
