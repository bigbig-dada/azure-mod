# apmod 架构说明

## 1. 分层设计

项目按“核心库 + 表现层”分层，严格禁止核心库直接读写 `std::cin` / `std::cout` / `std::cerr`：

1. **核心库（`include/apmod/` + `src/` -> `apmod_core`）**
   - `types.hpp`：纯数据结构与显式 `Result<T>` / `Status` 返回类型（不跨边界抛异常）。
   - `ini_parser`：纯文本流解析器（`parse_ini_document` / `parse_ini_stream`），兼容 UTF-8 BOM、CRLF、`;` 注释；提取 `[TextureOverride*]` / `[ShaderOverride*]`、`[Resource*]` 文件引用及重复声明、`[Key*]` 快捷键、`[Constants]` 持久化/切换变量。
   - `mod_store`：目录扫描与安全启停（拒绝路径穿越和重名覆盖，忽略 `.` 开头目录）。
   - `conflict_checker`：无 I/O 纯函数 `find_conflicts` + 目录扫描封装 `check_mods_dir`，输出按 Hash 与 Mod 名确定性排序。
   - `hash_catalog`：轻量 Hash 角色映射表（支持部位、分类与 `deprecated` 过期标记），用于不依赖目录名的自动归类与版本失效提示。
   - `mod_index`：增量索引与健康诊断引擎（`index_mods_dir`），基于 `mtime + size` 将解析缓存写入应用缓存目录（不污染 `Mods/`），统一输出角色归类、健康诊断（断链资源、路径越界、空 Mod、无 Override、非法/过期 Hash、重复资源、跨 Mod 冲突）与缓存命中统计。
2. **命令行前端（`apps/apmod_cli/` -> `apmod`）**
   - 仅负责命令行参数解析、调用 `apmod_core`、格式化文本输出和退出码映射（`list` / `check` / `enable` / `disable` / `scan` / `doctor` / `inspect`）。
3. **后续扩展位（保持按需演进，避免提前过度设计）**
   - **Preset（预设方案）与撤销历史**：状态文件存放在应用数据目录（如 `%APPDATA%/apmod`），**不写入游戏 `Mods/` 目录**，支持冲突互斥切换与操作回退。
   - **桌面 GUI（Dear ImGui / Tauri）**：直接链接 `apmod_core` 复用索引、缓存、诊断与分类能力。
   - **3D 预览与资产解析**：在独立模块中读取 `.vb`/`.ib`/`.dds` 资产并在 GUI 视口预览。

## 2. 已知边界

- 仅管理 `mods_dir` 下的顶层 Mod 子目录，不修改根目录散落文件。
- 冲突检测当前只解析静态 `hash` / `match_first_index`，尚未求值 `.ini` 中的 `[Constants]` 与 `$var` 动态分支。
