#pragma once

#include "apmod/player_log.hpp"

#include <chrono>
#include <memory>

namespace apmod {

struct UnityLaunch {
    struct CloseProcess {
        void operator()(void* handle) const;
    };

    std::unique_ptr<void, CloseProcess> process;
    unsigned long pid = 0;
    std::filesystem::path log;
};

Result<std::filesystem::path> resolve_unity_player(const std::filesystem::path& executable);
Result<UnityLaunch> launch_dx12(const std::filesystem::path& executable);
Result<Direct3DVersion> wait_for_direct3d(const UnityLaunch& launch, std::chrono::seconds timeout,
                                         const std::atomic_bool* stop = nullptr);

} // namespace apmod
