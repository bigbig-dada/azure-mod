# apmod

轻量、高性能、零第三方依赖的 Mod 管理与 `.ini` Hash 冲突检测工具（C++17）。

核心逻辑与界面/命令行解耦：所有管理与解析能力位于静态库 `apmod_core`，当前提供命令行前端 `apmod`，后续可直接接入桌面 GUI（如 Dear ImGui / Tauri）或本地 IPC 协议而无需重写核心。

## 目录结构

```text
├── include/apmod/         # 对外公开的核心库头文件（不含标准输入输出）
├── src/                   # 核心库实现（ini 解析、目录管理、冲突检测）
├── apps/apmod_cli/        # 命令行前端（仅负责参数解析与展示）
├── tests/                 # C++ 单元测试 + CLI 端到端集成测试
├── docs/architecture.md   # 架构分层与扩展边界说明
├── CMakeLists.txt         # 跨平台构建（Windows MSVC / MinGW / Linux / VS Code）
└── Makefile               # WSL / Linux 快速构建与测试入口
```

## 构建与测试

### WSL / Linux（无需 CMake）

```bash
make test          # 编译库、CLI、单元测试并执行全部测试
./build/apmod      # 查看命令用法
```

### Windows / VS Code（CMake）

```powershell
cmake -B build -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## 常用命令

```bash
apmod <mods_dir> list                 # 列出所有 Mod 及开关状态
apmod <mods_dir> check                # 扫描已启用 Mod 的 .ini 冲突（有冲突退出码为 1）
apmod <mods_dir> enable <mod_name>    # 启用 Mod（安全去除 DISABLED_ 前缀）
apmod <mods_dir> disable <mod_name>   # 禁用 Mod（安全添加 DISABLED_ 前缀）
apmod <mods_dir> scan [--catalog <file>] [--cache <file> | --no-cache]
                                      # 增量扫描 Mod 库（资产计数、角色归类、健康状态与缓存命中）
apmod <mods_dir> doctor [--catalog <file>] [--cache <file> | --no-cache]
                                      # 健康诊断（断链资源、越界路径、空 Mod、过期 Hash、冲突）
apmod <mods_dir> inspect <mod_name> [--catalog <file>] [--cache <file> | --no-cache]
                                      # 查看单个 Mod 的 Override / Resource / Key / Constants 详情
```

Hash 角色映射表采用轻量竖线分隔格式（UTF-8，`#`/`;` 注释）：

```text
# hash | target | part | category | status (可选: active | deprecated:说明)
1a2b3c4d | 今汐 | Body | Character
deadbeef | 长离 | Weapon | Weapon | deprecated:2.1 已更新
```
