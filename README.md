# apmod · 蓝色星原 DX12 Mod 加载器与桌面管理器

apmod 面向 Windows 版《蓝色星原：旅谣》（Azur Promilia）。我们希望玩家装上角色外观 Mod 后，**日常游玩的帧率接近不加载 Mod 时的水平，战斗中连续切换角色也不会明显卡顿**。

体验参考《鸣潮》的 Overtone 与 Timbre：加载器负责游戏内绘制，桌面管理器负责挑选和管理外观。apmod 针对蓝原独立开发，不以兼容鸣潮 Mod 为目标。

## 玩家最终能做什么

1. **按角色选外观。** 导入 Mod 后，在桌面管理器里按角色浏览，预览模型和贴图，检查缺失资源与冲突，保存不同的外观组合。
2. **用 DX12 启动蓝原。** 选择预设后启动游戏，确认当前客户端实际使用 Direct3D 12；如果无法启用，明确提示原因。
3. **在游戏里流畅切人。** 提前准备队伍成员的模型和贴图。角色 A 切到 B 再切回 A 时，复用已就绪的资源，不在切换那一帧重新读文件、创建纹理或等待整批上传。

## 当前能用到哪一步

**无需安装游戏，就能在 Windows 桌面管理器中导入、搜索、检查和启停外观。** 独立的 DX12 预览窗口可以播放两套原创角色的骨骼动作，暂停、旋转并切换角色。Windows 管理器和命令行都能请求 Unity 使用 DX12，并核对这次启动的日志。尚未验证蓝原客户端是否支持此启动方式，也不能在游戏中替换外观。

| 已实现 | 能验证什么 | 还不能验证什么 |
| --- | --- | --- |
| Windows 桌面管理器 | 目录导入、搜索筛选、单套 3D 预览与双套对比、受保护启停、回收与恢复、预设切换与撤销、备份与合并恢复、文件完整性检查 | 游戏内实时换装、完整的蓝原 Mod 格式兼容性 |
| 命令行管理 | 批量脚本调用、操作预演、资源诊断和清单比对 | 运行中更新游戏资源 |
| Unity 启动与日志检查 | Windows 桌面和命令行请求 DX12，按本次启动的独立日志识别 DX11 / DX12 和证据行；也支持离线检查 | 蓝原客户端的启动兼容性、游戏内 Mod 是否生效 |
| 内存预加载 | 对所选 Mod 的文件去重、检查文件预算、解析 DDS，随后从内存切换资源集合 | 游戏内资源调度 |
| 异步槽位缓存原型 | 3–4 槽按字节预算后台预热、LRU 淘汰、当前槽位固定、未就绪回退默认槽位 | 尚未绑定实际 D3D12 资源生命周期和游戏内加载器 |
| Windows DX12 角色预览 | 上传前检查显存预算、共享上传暂存区、静态模型、多部件/多贴图、四权重 GPU 蒙皮、姿态复用、2–4 槽切换、预览内 `F5` 异步重载、A → B → A 像素回读 | 游戏内显存占用、游戏动画、蒙皮格式和蓝原实机替换 |
| 绘制匹配缓存 | 用 Hash、起始索引和索引数选中预加载的外观，缓存命中及未匹配结果 | 游戏资源标识、动态 INI 分支、真实绘制流的命中率 |
| Windows DX12 纹理微基准 | 在硬件或 WARP 上交替绑定两张贴图，核对 GPU 回读结果 | 游戏帧率损失、切人时的帧时间峰值 |

下一步用真实蓝原 Mod 样例确认角色部件和资源布局，再做客户端对照测试。详见[架构与性能验收](docs/architecture.md)。

## 在 Windows 桌面管理外观

双击新构建的 `apmod_manager.exe`，点击“打开 Mod 库”选择包含各套外观的根目录（也可以是空目录）。也可以从 PowerShell 启动并指定可选的角色映射表：

```powershell
.\apmod_manager.exe .\Mods
.\apmod_manager.exe .\Mods --catalog .\catalog.txt
```

- **导入外观**：选择库外已解压的单套 Mod 目录，或直接把一个目录 / `.zip` 包拖入窗口，核对来源和目标库后再确认。ZIP 会在临时目录解压并通过同一套 INI、资源路径和复制校验链，支持常见 ZIP_STORED / DEFLATE 包，拒绝越界路径、链接、加密和 ZIP64。会复制整个目录，导入后默认禁用，不修改下载源。只导入可信文件。
- **查找与诊断**：在搜索框输入名称，或加载下方说明的 Hash 角色映射表后搜索角色。可按启停状态或“有问题”筛选，选中行后查看实际目录、资源问题、冲突和按键。
- **启停**：界面启用时始终检查目标组合，冲突、缺失和空资源会阻止启用。禁用可以直接操作。手动改过文件后按 `F5` 重新解析。启停只更改外观目录名，不会改变正在运行的游戏。
- **回收与恢复**：选中外观，点击“移入回收区”并核对目录。点击右上角的“回收区”可选中一套外观，恢复后仍为禁用。同名时不会覆盖，回收不会释放磁盘空间。按钮数字是当前库中的回收数量。
- **外观预设**：输入名称后点“保存当前组合”，记录全库的启停状态，不只保存搜索结果。覆盖同名预设需再次确认。选中预设点“预览切换”，核对完整改名清单后再确认；“预览撤销”可回退最近一次切换。两种操作都会复查目标组合，若确认时清单已变，请重新预览。关闭窗口不会执行尚未确认的切换。
- **备份与恢复**：在“外观预设”里点“备份全部”，保存为库外新的 `.apbak` 文件。备份不含外观文件或撤销记录。点“恢复备份”核对新增、同名替换、内容相同和仅本地保留的预设，确认后才写入，不会切换外观。若备份或本地预设已变，请重新预览。本地预设损坏时，“确认修复”会先另存 `.damaged` 原件，已有副本不会被覆盖。
- **文件校验**：确认文件可信后，点击列表下方的“文件校验”→“保存清单”，选一个库外的新文件（`.apcheck`）。以后用“比对清单”查看新增、修改和缺失的文件。校验包含已禁用的外观，不受搜索和筛选影响，单纯启停不算修改。扫描中可点“停止并关闭”。清单与命令行通用，不含文件内容，不能用来修复外观。
- **3D 预览**：选中一套[支持的模型](#用自己的模型预览)，点击“3D 预览”。禁用的外观也能看，不改变启停状态。默认使用硬件 DX12，也可勾选“软件 (WARP)”。左键横拖或按左右方向键旋转，上下拖动或按上下方向键调整俯仰，滚轮缩放，`R` 复位，有骨骼时按 `P` 暂停或继续，`F5` 异步重载当前外观，`Esc` 退出。加载完成后可继续操作管理器；修改文件后可直接在预览窗按 `F5` 刷新，校验或显存超限时保留原外观，窗口标题会显示具体失败原因。
- **对比预览**：在主列表选中第一套，点击“对比预览”，从全库按名称、目录或角色搜索第二套，点“开始对比”。不会改变主列表的筛选、选中项或外观启停状态。两套资源文件合计上限为 512 MiB。按 `1` / `2` 指定外观或按空格来回切换，视角和暂停姿态保持不变；按 `F5` 会一起异步重载两套外观，任一套失败则保留原画面。

右下角的 **DX12 启动…** 不需要打开 Mod 库，也不会加载外观。有两种用法：

- **选择程序…**：仅选择可信且允许直接运行的本地 Unity 程序。核对完整路径和参数后点“确认启动”。管理器会显示进程 ID 与本次日志位置，最多等待 60 秒，给出 DX12、DX11 或无法确认的结果。点“停止检查并关闭”不会结束已启动的客户端。
- **检查日志…**：如果游戏要求通过官方启动器进入，请照常启动，等画面出现后选择本次的 `Player.log`。离线检查不启动程序，也不能判断所选日志是否来自当前进程。即使程序已经退出，日志仍可能显示 DX12。

离屏回放仍使用命令行。以下早期演示包不含管理器。

## 不装游戏，先试一次 DX12 角色切换

解压 `apmod-skin-demo-win64.zip` 后，双击 `Preview.cmd`，或在解压目录用 PowerShell 运行：

```powershell
.\apmod.exe .\Mods preview Nova Ember
```

默认播放星空法师 Nova 的动作。按 `P` 暂停或继续，`空格` 切换角色，`1` / `2` 直接选择 Nova / 狐耳护卫 Ember；命令行选择 3–4 套时也可用 `3` / `4`。按住鼠标左键横拖或按左右方向键旋转，上下拖动或按上下方向键调整俯仰，滚轮缩放，`R` 复位，`F5` 异步重载当前目录的更新文件，`Esc` 退出。暂停后切换仍保留姿态和观察角度，磁盘上的 `DISABLED_Ember` 不会被启用。旧版静态模型也能预览，但不会播放动作。

### 验证蒙皮与切换

```powershell
.\apmod.exe .\Mods preview Nova Ember --pose 1 --capture .\Frames
.\apmod.exe .\Mods preview Nova Ember --bench-skin
```

- `--pose` 取 −1 到 1，指定后窗口从该姿态暂停开始。离屏导出默认姿态为 0（原始网格，不执行蒙皮）。`--capture` 要求输出目录**尚不存在**。
- 第一条按 Nova → Ember → Nova 导出 `01-A.bmp`、`02-B.bmp`、`03-A.bmp`，逐像素核对首尾两帧。预期 `dispatches=2 reused=1`：两次 GPU 蒙皮，第三帧直接复用 Nova 的结果。
- 第二条要求两套模型都带骨骼，预热 4 次后交替计算 60 个不同姿态。`gpu_ms` 是这 60 次计算和缓冲状态转换的总耗时，`mean_us` 是单次平均值，不包含画面绘制。两个命令均可追加 `--warp` 进行软件渲染验证。

### 验证绘制匹配

```powershell
.\apmod.exe .\Mods preview Nova Ember --pose -1 --capture .\Reverse --draw a9d00001 0 11202 --draw a9d00001 0 11796
.\apmod.exe .\Mods bench Nova Ember --iterations 100000 --draw a9d00001 0 11796 --draw a9d00001 0 11202 --draw a9d00001 0 3 --draw 00000000 0 0
```

每个 `--draw` 给出 **Hash、起始索引、索引数**。第一条给离屏预览两个请求，按第一个 → 第二个 → 第一个回放。尽管命令中 Nova 在前，画面应为 **Ember → Nova → Ember**。没有匹配到外观会报错，不输出误导性的画面；不传 `--draw` 时按所选 Mod 顺序直接绘制。

第二条只测 CPU 查找，先用全部请求预热一轮，再循环计时。样例前两个请求命中不同角色，后两个分别是索引数不符和未知 Hash。预期 `hits=50000 negative_hits=50000 misses=0 candidates=0`，即重复的未匹配请求也无需再查规则。这些独立测试不能证明游戏内切换没有卡顿。

### 只测纹理采样

如果使用早期的 `apmod-dx12-demo-win64.zip`，在对应的解压目录运行：

```powershell
.\apmod.exe .\Mods bench A B --dx12
```

样例中的 `A` 和 `DISABLED_B` 各有一张 2048 × 2048 贴图和一个缓冲文件。预期显示 `unique_assets=4`，回读值为 `first_rgba=0x80402010` 和 `second_rgba=0xff1234cd`。这表明程序读到了两套不同的贴图，`B` 在磁盘上仍处于禁用状态。

如果没有可用的 DX12 硬件，可追加 `--warp` 做软件渲染验证。只想测内存预加载时，去掉 `--dx12` 即可。

## 从源码构建

项目使用 C++17。源码不包含上述二进制测试包或游戏资产；单元测试会自行构造数据。

### Windows（Visual Studio、Windows SDK 和 CMake）

```powershell
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\apmod.exe   # 使用 Visual Studio 生成器时，查看命令用法
```

Windows 测试包含临时库的原生窗口操作（会短暂弹出确认框）、模拟 Unity 进程的启动和日志检查，以及 WARP 像素回读，需要系统提供 D3D12、DXGI 和 D3DCompiler 47。CMake 找到 Python 3 时还会用两套原创样例运行完整预览测试。要自己生成样例，在项目根目录运行：

```powershell
python .\tools\make_character_demo.py .\Mods
.\build\Release\apmod_manager.exe .\Mods    # 选中任意一套，点击“3D 预览”
.\build\Release\apmod.exe .\Mods preview Nova Ember
```

生成器只用 Python 标准库，不会覆盖已有同名样例。两套角色共用合成 Hash `a9d00001`，用网格索引数区分，专供回放测试，不对应游戏资源。

### WSL / Linux（G++、Make 和 OpenSSL 开发库）

Linux 通过 OpenSSL 的 libcrypto 计算 SHA-256，Ubuntu 需要 `libssl-dev`。Windows 直接使用系统自带的 CNG。

```bash
make test
./build/apmod      # 查看命令用法
```

Linux 版支持目录管理、解析和 CPU 基准，不支持 `preview`、`bench --dx12` 或 `launch-dx12`。下文用 `apmod` 代表编译出的可执行文件。

## 核对 Unity 是否使用 DX12

### 启动并检查（Windows）

仅用于**可信且允许直接运行**的本地 Unity Player。将下面的示例路径换成程序本身，不要选下载的 Mod 或更新器。若游戏要求从官方启动器进入，请使用下方的离线检查。该命令不会加载外观，也不会改写游戏的启动配置。

```powershell
.\apmod.exe "C:\Games\Example\Example.exe" launch-dx12 --timeout 60
```

- 程序旁需有 `UnityPlayer.dll` 和同名的 `Example_Data` 目录。目录结构不是安全认证。
- apmod 请求 `-force-d3d12`，并通过 `-logFile` 指定 `%LOCALAPPDATA%\apmod\launches\<本次目录>\Player.log`。命令行打印进程 ID 和日志路径。每次新建目录，不读取旧日志；退出后可自行清理不再需要的日志。
- `--timeout` 可省略，默认等 60 秒，可设为 1–600 秒。核实 DX12 返回 0；回退到 DX11、启动失败、进程提前退出或超时未能确认返回 1；参数错误返回 2。检查结束不会关闭客户端。实时检查只读不超过 8 MiB、末行已换行的日志，必要时可在退出后离线复核。

### 离线检查（Windows / Linux）

在客户端完成图形初始化后，传入**本次启动**的 Unity 日志，而不是 Mod 目录。也可以只读检查复制出来的日志：

```powershell
.\apmod.exe .\Player.log check-dx12
```

- `Unity: backend=D3D12 line=42` 表示第 42 行记录了 Direct3D 12，退出码为 0。若显示 `D3D11`，则本次记录使用 DX11，退出码为 1。
- 只认 `Direct3D:` 段的 `Version:`，不把 `-force-d3d12`、显卡功能级别 `[level 12.1]` 或报错中的 DX12 字样当作依据。出现新的引擎或设备初始化记录时，之前的结果失效。
- 日志不可读、记录不完整或格式无法识别时返回 1，参数错误返回 2。命令不能判断日志是否来自当前游戏，也不能证明 Mod 已加载。

## 用自己的模型预览

```powershell
apmod <mods_dir> preview <mod_a> <mod_b> [mod_c] [mod_d] [--warp] [--gpu-budget-mib <n>] [--pose <-1..1>] [--capture <new_dir>]
```

管理器可选单套预览或两套对比，命令行 `preview` 需选 2–4 个不同的 Mod，按 `1`–`4` 直接切换，空格循环切换。两种入口都只加载所选 Mod，分两步检查预算：

- **文件**：读取前检查资源文件合计是否超过 512 MiB。
- **GPU**：上传前按设备要求的实际分配大小检查 DXGI 当前剩余预算。命令行可用 `--gpu-budget-mib 16` 额外限制角色上传峰值（整数 1–16384 MiB，交互、截图和 `--bench-skin` 都适用）。超限时报告所需和可用字节数，不显示预览窗口，也不创建截图目录。

命令行按字节报告 `resident`（角色常驻资源，包括骨骼矩阵）、`staging`（上传时共享的临时缓冲）和 `peak`（两者之和）。这不含渲染目标、截图读回和驱动开销，不是进程显存峰值。统一内存设备（`uma=1`）只看 `local_available`，其他设备还会单独检查传输用的 `nonlocal_available`。剩余预算是上传前的快照，不会为预览预留内存。

每个目录的有效 INI 必须用 `[Resource*]` 的 `filename` 引用 **DDS 漫反射贴图**和**网格**。单部件继续使用一份网格加一张贴图；多部件预览按文件主名配对，例如 `body.obj` + `body.dds`、`head.obj` + `head.dds`。只有一张 DDS 时可由所有部件共享。VB/IB 部件使用同主名的 `body.vb` / `body.ib`，可选 `body.skin`。以下是单部件 OBJ 的最小配置：

```ini
[ResourceMesh]
filename = body.obj

[ResourceDiffuse]
filename = outfit.dds
```

- **OBJ**：支持三角形和四边形，面角格式为 `v/vt` 或 `v/vt/vn`。必须有 UV，读取时翻转 V；没有法线时生成面法线。不加载 MTL。OBJ 文件最大 64 MiB。
- **二进制网格**：把上例的 `body.obj` 换成 `body.vb`，再加一个 `[ResourceIndices]` 段，写入 `filename = body.ib`。顶点每个 32 字节，依次为位置 XYZ、法线 XYZ、UV 两分量，均为小端 float32。索引为从 0 开始的小端 uint32，每三个组成一个三角形。UV 原点在贴图左上角。
- **坐标与限制**：Y 向上，正面朝 +Z，同一套外观的所有部件共同居中并等比缩放，最多 64 个部件。每套合计上限 100 万顶点（OBJ 按面角计）、600 万索引。使用 DDS 最高分辨率层，透明度低于 0.5 的像素不绘制。这些是独立预览约定，不是已确认的蓝原资源格式。

### 可选骨架（仅 VB/IB）

在 INI 增加 `[ResourceSkin]`，写入 `filename = body.skin`。不提供该文件时走静态路径；OBJ 不接受骨架。`.skin` 使用 apmod 自定义的 **APS1** 小端布局，不是蓝原的骨骼或动画文件：

| 顺序 | 字节布局 | 要求 |
| --- | --- | --- |
| 文件头 | ASCII `APS1`、uint32 骨骼数、uint32 顶点数 | 1–64 根骨骼，顶点数与 VB 一致 |
| 每根骨骼 | int32 父索引、float32 旋转中心 XYZ、float32 最大转角 | 根为 −1，否则指向之前的骨骼；中心是原始模型的绝对坐标，转角在 ±π 弧度内 |
| 每个顶点 | 4 个 uint8 骨骼索引，随后 4 个 uint8 权重 | 所有索引有效，权重之和为 255，不允许尾随字节 |

当前动作由同一个姿态参数控制，各关节绕 Z 轴旋转，角度为最大转角乘姿态值。骨骼中心随网格一起归一化，各分量必须有限且归一化后绝对值不超过 1024。预览按原始网格取景，大幅动作可能出框。

### 静态绘制条件

样例中的 `[TextureOverridePreview]` 使用 `hash`、`match_first_index` 和 `match_index_count`。Hash 写 8 或 16 位十六进制，不带 `0x`；其余两个字段是可选的十进制 uint32。省略即通配，写 `0` 则要求精确为 0。具体条件多的规则优先，同级按 Mod 选择顺序、INI 路径、段落顺序匹配。只选择整套外观，不执行动态命令。未支持的条件、无效值以及 `ShaderOverride` 不参与回放。

## 常用命令

```bash
apmod <mods_dir> list                 # 列出所有 Mod 及开关状态
apmod <mods_dir> check                # 扫描已启用 Mod 的 .ini 冲突（有冲突退出码为 1）
apmod <mods_dir> install <source_dir> [--dry-run] # 复制已解压的 Mod，默认禁用
apmod <mods_dir> install-zip <archive.zip>           # 安全解压到临时目录后复用 install 校验链
apmod <mods_dir> enable <mod_name> [--check] [--dry-run] # 启用，可先核对目标组合
apmod <mods_dir> disable <mod_name> [--dry-run]   # 禁用 Mod
apmod <mods_dir> uninstall <mod_name> [--dry-run] # 移入当前库的回收区
apmod <mods_dir> trash                # 列出可恢复的 Mod
apmod <mods_dir> restore <mod_name> [--dry-run]   # 恢复为禁用状态
apmod <mods_dir> preset save <name>   # 保存当前启停状态，同名则更新
apmod <mods_dir> preset list          # 列出当前 Mod 库的预设
apmod <mods_dir> preset apply <name> [--dry-run]  # 应用或只预览改名清单
apmod <mods_dir> preset undo [--dry-run]          # 撤销或预览撤销上一次预设切换
apmod <mods_dir> preset backup <new_file>         # 备份全部已保存预设
apmod <mods_dir> preset restore <file> [--replace] [--dry-run] # 合并备份，不切换 Mod
apmod <mods_dir> integrity save <new_file>        # 保存文件校验清单
apmod <mods_dir> integrity check <file>           # 报告新增、修改和缺失的文件
apmod <mods_dir> scan [--catalog <file>] [--cache <file> | --no-cache]
                                      # 增量扫描 Mod 库（资产计数、角色归类、健康状态与缓存命中）
apmod <mods_dir> doctor [--catalog <file>] [--cache <file> | --no-cache]
                                      # 健康诊断（断链资源、越界路径、空 Mod、过期 Hash、冲突）
apmod <mods_dir> inspect <mod_name> [--catalog <file>] [--cache <file> | --no-cache]
                                      # 查看单个 Mod 的 Override / Resource / Key / Constants 详情
```

`scan`、`doctor`、`inspect` 默认按 Mod 库路径隔离索引缓存。`--cache` 应指向库外的新文件或已有 apmod 索引，不要指定 Mod 文件或 Hash 表。缓存被占用、无法识别或不能写入时会提示 `cache not updated`，不影响扫描结果和诊断退出码。`--no-cache` 不读写缓存，适合在手动修改 INI 后强制复查。

## 分析实机帧时间 CSV

`tools/analyze_frames.py` 直接读取 PresentMon 或 CapFrameX 导出的 CSV，自动识别 `MsBetweenPresents` / `FrameTime` 等常见列名，并支持逗号和分号分隔。按 **A 原版、B 空载、C 启用 Mod** 的顺序传入：

```bash
python tools/analyze_frames.py captures/A.csv captures/B.csv captures/C.csv \
  --labels A B C --switch-at 12.4,30.1 --window-ms 100 --json report.json
```

- `Avg FPS` 由全部帧时间平均值换算；`1% Low FPS` 使用最慢 1% 帧的平均值，样本不足一帧时取最慢帧。
- `P99 ms` 是最近秩法的第 99 百分位帧时间，同时给出对应的 `P99 FPS`。
- `Loss vs base` 按 `(A 组 FPS − 当前组 FPS) / A 组 FPS × 100%` 计算，负数表示当前组更快。
- `--switch-at` 使用同一段录制的绝对秒数；每个切换点输出 ±窗口内的最大帧时间、峰值 FPS、相对中位数的超出值和长帧次数。没有时间列时按帧时间累计生成时间轴。

脚本只分析提供的样本，不替代固定场景、画质、驱动和客户端版本的实机对照。合成数据测试见 `tests/test_analyze_frames.py`。

## 安装与恢复

先解压到 Mod 库外，再指定单套外观所在的文件夹。下面的命令不会修改下载目录：

```bash
apmod ./Mods install ./Downloads/Nova --dry-run
apmod ./Mods install ./Downloads/Nova
apmod ./Mods enable Nova --check
apmod ./Mods uninstall Nova
apmod ./Mods trash
apmod ./Mods restore Nova
```

- `install` 要求源与库互不包含，拒绝链接、目录联接和特殊文件。在复制前和复制到 `.apmod-install` 后，均会检查有效 INI 是否包含可识别的条目，以及其中的静态文件引用是否越界、缺失或为空。成功才改名为 `DISABLED_名称`，不覆盖同名 Mod。仅导入可信来源的目录，静态检查不代表内容安全或游戏兼容。
- `enable --check` 检查启用后的组合，有 Hash 冲突或静态资源错误就不改名。单独的 `enable` 仍只改名。`--dry-run` 不写盘，不能预判磁盘空间或写入权限问题。
- `uninstall` 将整套目录移到库内 `.apmod-trash/名称`，不删除文件、也不释放空间。每个名称只保留一份，重名会停止。用 `trash` 显示的名称恢复，恢复后仍需手动启用。不要在安装或切换期间同时修改目录。

## 常驻资源与 DX12 测试

选择两个不同的 Mod，每个至少有一个 `[Resource*]` 段通过 `filename` 引用文件。使用 `--dx12` 时，两套 Mod 都必须引用受支持的 DDS 贴图。可用实际目录名或唯一的去禁用前缀名称，实际目录名优先。测试不会启停 Mod、修改目录或更新索引缓存。

```powershell
apmod ./Mods bench A B --iterations 10000 --budget-mib 512
apmod ./Mods bench A B --dx12
apmod ./Mods bench A B --dx12 --warp
```

- `Preload`：只预加载所选 Mod 的静态文件引用。按规范路径去重，合计文件内容超过预算则在读取资源前返回错误。默认 512 MiB，可设 1–16384 MiB；不含元数据和 GPU 内存。非 DDS 文件按原始字节保存。
- `CPU selection+touch`：交替选择两套内存资源，读取每个文件的首尾字节。默认 10000 次，可设 2–100000 次。每批最多 64 次；`p50_ns`、`p99_ns` 和 `max_ns` 是各批次单次平均耗时的分位数及最大值，不是单次延迟峰值。
- `--dx12`：仅 Windows，各取第一张 DDS 的最高分辨率层，另行检查 DXGI 预算，用共享暂存区上传一次，交替绑定后用计算着色器读取左上角像素。`gpu_ms` 是整批 GPU 命令的时间，不包含上传、回读；像素输出按 `0xAABBGGRR` 打包，sRGB 采样会转为线性值。`--warp` 使用软件渲染，只用于验证正确性。
- 支持传统及 DX10 头的单张二维 DDS：RGBA8、BGRA8、BC1–5、BC7 的 UNORM 和适用的 sRGB 变体。立方体、数组、损坏或截断的 DDS 会报错。

`bench` 不绘制角色模型，也不包含游戏帧调度和真实场景切换，不能换算为游戏帧率损失。

## 切换预设

```bash
apmod ./Mods preset save 日常
# 用 enable / disable 调整组合后，再保存另一套
apmod ./Mods preset save 拍照
apmod ./Mods preset apply 日常 --dry-run
apmod ./Mods preset apply 日常
apmod ./Mods preset undo
```

- 预设只切换保存过的 Mod，后来新增的保持原状。若有缺失、去掉禁用前缀后重名、目标路径被占用，或切换后的启用组合存在 Hash 冲突、越界路径、缺失或空资源，则不执行改名。
- `--dry-run` 不写入目录或状态文件。`undo` 只恢复最近一次实际切换的目录，不撤销独立的 `enable` / `disable`；若这些目录已被手动改名则拒绝撤销。命令行 `undo` 按原样恢复，即使原组合存在冲突；桌面管理器的撤销会重新检查冲突和资源，发现问题时不改名。
- 每个 Mod 库独立保存状态。Windows 使用 `%APPDATA%/apmod`，Linux 使用 `$XDG_DATA_HOME/apmod`（默认 `~/.local/share/apmod`），不在游戏目录中写入预设。

## 备份预设和检查文件

```bash
apmod ./Mods preset backup ./looks.apbak
apmod ./Mods preset restore ./looks.apbak --dry-run
apmod ./Mods preset restore ./looks.apbak
apmod ./Mods integrity save ./files.apcheck
apmod ./Mods integrity check ./files.apcheck
```

- 两种文件都要保存到 **Mod 库外的已有目录**，不得覆盖原文件。备份只包含已保存的预设，不包含 Mod 文件、绝对路径或撤销记录。恢复会合并预设，不改启停状态；缺少的 Mod 要在应用预设前自行装回。
- 同名且内容相同的预设跳过，内容不同则整批不写入。先加 `--replace --dry-run` 查看替换清单，确认后去掉 `--dry-run`。如果本地预设文件无法解析，`--replace` 会先另存 `.damaged` 副本；副本已存在则停止。不要把预设恢复和回收区的 `restore` 混用。
- 校验清单记录每个 Mod 内所有普通文件的相对路径和 SHA-256，包括禁用和隐藏的子项。忽略库顶层的隐藏目录和散放文件，拒绝链接和同名 Mod。正常启停不算内容变化。检查不写盘，发现新增、修改、缺失或读取错误返回 1，全部一致返回 0。
- 备份和清单各限 64 MiB 正文，带校验值用于识别意外损坏，不验证发布者身份。请在确认文件可信时创建清单，并单独保存原始文件；清单本身不能修复数据。

## Hash 角色映射表

采用轻量竖线分隔格式（UTF-8，`#`/`;` 注释）：

```text
# hash | target | part | category | status (可选: active | deprecated:说明)
1a2b3c4d | 示例角色 A | Body | Character
deadbeef | 示例角色 B | Weapon | Weapon | deprecated:示例旧版本
```
