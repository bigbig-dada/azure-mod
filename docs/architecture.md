# apmod 架构说明

## 1. 分层设计

项目按“核心库 + 表现层”分层，严格禁止核心库直接读写 `std::cin` / `std::cout` / `std::cerr`：

1. **核心库（`include/apmod/` + `src/` -> `apmod_core`）**
   - `types.hpp`：纯数据结构与显式 `Result<T>` / `Status` 返回类型（不跨边界抛异常）。
   - `ini_parser`：纯文本流解析器（`parse_ini_stream`），兼容 UTF-8 BOM、CRLF、`;` 注释；静态提取 `[TextureOverride*]` / `[ShaderOverride*]` 下的 `hash` 与 `match_first_index`。
   - `mod_store`：目录扫描与安全启停（拒绝路径穿越和重名覆盖，忽略 `.` 开头目录）。
   - `conflict_checker`：无 I/O 纯函数 `find_conflicts` + 目录扫描封装 `check_mods_dir`，输出按 Hash 与 Mod 名确定性排序。
2. **命令行前端（`apps/apmod_cli/` -> `apmod`）**
   - 仅负责命令行参数解析、调用 `apmod_core`、格式化文本输出和退出码映射。
3. **后续扩展位（保持按需演进，避免提前过度设计）**
   - **Preset（预设方案）**：状态文件存放在应用数据目录（如 `%APPDATA%/apmod`），**不写入游戏 `Mods/` 目录**，避免污染运行环境。
   - **桌面 GUI（Dear ImGui / Tauri）**：直接链接 `apmod_core` 复用全部逻辑。
   - **资产索引与 3D 预览**：在独立模块中解析角色 Hash 映射表与 `.vb`/`.ib`/`.dds` 文件。

## 2. 已知边界

- 仅管理 `mods_dir` 下的顶层 Mod 子目录，不修改根目录散落文件。
- 冲突检测当前只解析静态 `hash` / `match_first_index`，尚未求值 `.ini` 中的 `[Constants]` 与 `$var` 动态分支。
