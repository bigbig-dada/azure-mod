# apmod · 蓝色星原 DX12 Mod 加载器与桌面管理器

apmod 面向 Windows 版《蓝色星原：旅谣》（Azur Promilia）。我们希望玩家装上角色外观 Mod 后，**日常游玩的帧率接近不加载 Mod 时的水平，战斗中连续切换角色也不会明显卡顿**。

体验参考《鸣潮》的 Overtone 与 Timbre：加载器负责游戏内绘制，桌面管理器负责挑选和管理外观。apmod 针对蓝原独立开发，不以兼容鸣潮 Mod 为目标。

## 玩家最终能做什么

1. **按角色选外观。** 导入 Mod 后，在桌面管理器里按角色浏览，预览模型和贴图，检查缺失资源与冲突，保存不同的外观组合。
2. **用 DX12 启动蓝原。** 选择预设后启动游戏，确认当前客户端实际使用 Direct3D 12；如果无法启用，明确提示原因。
3. **在游戏里流畅切人。** 提前准备队伍成员的模型和贴图。角色 A 切到 B 再切回 A 时，复用已就绪的资源，不在切换那一帧重新读文件、创建纹理或等待整批上传。

## 当前能用到哪一步

**无需安装游戏，就能在 Windows DX12 窗口播放两套原创角色的骨骼动作，暂停、旋转并切换角色。** 也可以输入绘制条件，检查缓存是否选对外观。尚不能启动蓝原或在游戏中替换外观，完整的桌面管理器也还未实现。

| 已实现 | 能验证什么 | 还不能验证什么 |
| --- | --- | --- |
| 命令行管理 | 扫描 INI、按映射表归类、诊断资源、启停目录、保存和撤销预设 | 游戏内实时换装、完整的蓝原 Mod 格式兼容性 |
| Unity 日志检查 | 离线识别 DX11 / DX12，指出对应日志行 | 自动关联本次启动、确认游戏内 Mod 已生效 |
| 内存预加载 | 对所选 Mod 的文件去重、检查预算、解析 DDS，随后从内存切换资源集合 | 显存预算、游戏内资源调度 |
| Windows DX12 角色预览 | 静态模型、四权重 GPU 蒙皮、姿态复用、A → B → A 像素回读 | 游戏动画、蒙皮格式、多材质和蓝原实机替换 |
| 绘制匹配缓存 | 用 Hash、起始索引和索引数选中预加载的外观，缓存命中及未匹配结果 | 游戏资源标识、动态 INI 分支、真实绘制流的命中率 |
| Windows DX12 纹理微基准 | 在硬件或 WARP 上交替绑定两张贴图，核对 GPU 回读结果 | 游戏帧率损失、切人时的帧时间峰值 |

下一步用真实蓝原 Mod 样例确认角色部件和资源布局，再做客户端对照测试。详见[架构与性能验收](docs/architecture.md)。

## 不装游戏，先试一次 DX12 角色切换

解压 `apmod-skin-demo-win64.zip` 后，双击 `Preview.cmd`，或在解压目录用 PowerShell 运行：

```powershell
.\apmod.exe .\Mods preview Nova Ember
```

默认播放星空法师 Nova 的动作。按 `P` 暂停或继续，`空格` 切换角色，`1` / `2` 直接选择 Nova / 狐耳护卫 Ember。按住鼠标左键横拖或按左右方向键旋转，`R` 回到正面，`Esc` 退出。暂停后切换仍保留姿态和观察角度，磁盘上的 `DISABLED_Ember` 不会被启用。旧版静态模型也能预览，但不会播放动作。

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

Windows 测试包含 WARP 像素回读，需要系统提供 D3D12、DXGI 和 D3DCompiler 47。CMake 找到 Python 3 时还会用两套原创样例运行完整预览测试。要自己生成样例，在项目根目录运行：

```powershell
python .\tools\make_character_demo.py .\Mods
.\build\Release\apmod.exe .\Mods preview Nova Ember
```

生成器只用 Python 标准库，不会覆盖已有同名样例。两套角色共用合成 Hash `a9d00001`，用网格索引数区分，专供回放测试，不对应游戏资源。

### WSL / Linux（G++ 和 Make）

```bash
make test
./build/apmod      # 查看命令用法
```

Linux 版支持目录管理、解析和 CPU 基准，不支持 `preview` 或 `bench --dx12`。下文用 `apmod` 代表编译出的可执行文件。

## 核对 Unity 是否使用 DX12

在客户端完成图形初始化后，传入**本次启动**的 Unity 日志，而不是 Mod 目录。Windows 和 Linux 都可以只读检查，也可以检查复制出来的日志：

```powershell
.\apmod.exe .\Player.log check-dx12
```

- `Unity: backend=D3D12 line=42` 表示第 42 行记录了 Direct3D 12，退出码为 0。若显示 `D3D11`，则本次记录使用 DX11，退出码为 1。
- 只认 `Direct3D:` 段的 `Version:`，不把 `-force-d3d12`、显卡功能级别 `[level 12.1]` 或报错中的 DX12 字样当作依据。出现新的引擎或设备初始化记录时，之前的结果失效。
- 日志不可读、记录不完整或格式无法识别时返回 1，参数错误返回 2。命令不能判断日志是否来自当前游戏，也不能证明 Mod 已加载。

## 用自己的模型预览

```powershell
apmod <mods_dir> preview <mod_a> <mod_b> [--warp] [--pose <-1..1>] [--capture <new_dir>]
```

选两个不同的 Mod。每个目录的有效 INI 必须用 `[Resource*]` 的 `filename` 引用**一张 DDS 漫反射贴图**和**一份网格**。预览只读取所选 Mod，文件内容合计上限为 512 MiB。以下是单材质 OBJ 的最小配置：

```ini
[ResourceMesh]
filename = body.obj

[ResourceDiffuse]
filename = outfit.dds
```

- **OBJ**：支持三角形和四边形，面角格式为 `v/vt` 或 `v/vt/vn`。必须有 UV，读取时翻转 V；没有法线时生成面法线。不加载 MTL。OBJ 文件最大 64 MiB。
- **二进制网格**：把上例的 `body.obj` 换成 `body.vb`，再加一个 `[ResourceIndices]` 段，写入 `filename = body.ib`。顶点每个 32 字节，依次为位置 XYZ、法线 XYZ、UV 两分量，均为小端 float32。索引为从 0 开始的小端 uint32，每三个组成一个三角形。UV 原点在贴图左上角。
- **坐标与限制**：Y 向上，正面朝 +Z，自动居中并等比缩放。每套上限 100 万顶点（OBJ 按面角计）、600 万索引。使用 DDS 最高分辨率层，透明度低于 0.5 的像素不绘制。这些是独立预览约定，不是已确认的蓝原资源格式。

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
apmod <mods_dir> enable <mod_name>    # 启用 Mod（安全去除 DISABLED_ 前缀）
apmod <mods_dir> disable <mod_name>   # 禁用 Mod（安全添加 DISABLED_ 前缀）
apmod <mods_dir> preset save <name>   # 保存当前启停状态，同名则更新
apmod <mods_dir> preset list          # 列出当前 Mod 库的预设
apmod <mods_dir> preset apply <name> [--dry-run]  # 应用或只预览改名清单
apmod <mods_dir> preset undo [--dry-run]          # 撤销或预览撤销上一次预设切换
apmod <mods_dir> scan [--catalog <file>] [--cache <file> | --no-cache]
                                      # 增量扫描 Mod 库（资产计数、角色归类、健康状态与缓存命中）
apmod <mods_dir> doctor [--catalog <file>] [--cache <file> | --no-cache]
                                      # 健康诊断（断链资源、越界路径、空 Mod、过期 Hash、冲突）
apmod <mods_dir> inspect <mod_name> [--catalog <file>] [--cache <file> | --no-cache]
                                      # 查看单个 Mod 的 Override / Resource / Key / Constants 详情
```

## 常驻资源与 DX12 测试

选择两个不同的 Mod，每个至少有一个 `[Resource*]` 段通过 `filename` 引用文件。使用 `--dx12` 时，两套 Mod 都必须引用受支持的 DDS 贴图。可用实际目录名或唯一的去禁用前缀名称，实际目录名优先。测试不会启停 Mod、修改目录或更新索引缓存。

```powershell
apmod ./Mods bench A B --iterations 10000 --budget-mib 512
apmod ./Mods bench A B --dx12
apmod ./Mods bench A B --dx12 --warp
```

- `Preload`：只预加载所选 Mod 的静态文件引用。按规范路径去重，合计文件内容超过预算则在读取资源前返回错误。默认 512 MiB，可设 1–16384 MiB；不含元数据和 GPU 内存。非 DDS 文件按原始字节保存。
- `CPU selection+touch`：交替选择两套内存资源，读取每个文件的首尾字节。默认 10000 次，可设 2–100000 次。每批最多 64 次；`p50_ns`、`p99_ns` 和 `max_ns` 是各批次单次平均耗时的分位数及最大值，不是单次延迟峰值。
- `--dx12`：仅 Windows，各取第一张 DDS 的最高分辨率层，上传一次，交替绑定后用计算着色器读取左上角像素。`gpu_ms` 是整批 GPU 命令的时间，不包含上传、回读；像素输出按 `0xAABBGGRR` 打包，sRGB 采样会转为线性值。`--warp` 使用软件渲染，只用于验证正确性。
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

- 预设只切换保存过的 Mod，后来新增的保持原状。若有缺失、去掉禁用前缀后重名、目标路径被占用，或切换后的启用组合存在 Hash 冲突，则不执行改名。
- `--dry-run` 不写入目录或状态文件。`undo` 只恢复最近一次实际切换的目录，不撤销独立的 `enable` / `disable`；若这些目录已被手动改名则拒绝撤销。撤销按原样恢复，即使原组合存在冲突。
- 每个 Mod 库独立保存状态。Windows 使用 `%APPDATA%/apmod`，Linux 使用 `$XDG_DATA_HOME/apmod`（默认 `~/.local/share/apmod`），不在游戏目录中写入预设。

## Hash 角色映射表

采用轻量竖线分隔格式（UTF-8，`#`/`;` 注释）：

```text
# hash | target | part | category | status (可选: active | deprecated:说明)
1a2b3c4d | 示例角色 A | Body | Character
deadbeef | 示例角色 B | Weapon | Weapon | deprecated:示例旧版本
```
