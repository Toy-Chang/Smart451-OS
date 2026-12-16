# Build & Deploy｜编译、校验、部署与恢复

## 1. 工具链选择

目标：在 Apple Silicon Mac 上产出能在 Windows CE 6.0 ARMV4I 车机上运行的 PE 程序。

| 方案 | 结果 | 结论 |
|---|---|---|
| Apple clang `--target=armv5te-pc-windows-msvc` | 实测仍输出 ARMv7 Thumb-2 COFF（含 `push.w` 等 32 位 Thumb 指令），且本机没有 `lld-link` | **不可用**：车机 ABI 是 ARMV4I，不能依赖 Thumb-2 |
| CeGCC 9.3.0（`arm-mingw32ce`），Docker 镜像 | 编译成功，产物在车机运行 | **采用** |
| VS2008 + CE 6 SDK（Windows VM） | 官方路线，需 x86 Windows 虚拟机 | 备选，未使用 |
| 在 macOS 上原生编译 CeGCC | 旧版 GCC 构建复杂 | 不推荐 |

镜像：`ghcr.io/enlyze/windows-ce-build-environment-arm`，在 [`tools/build.sh`](../tools/build.sh) 中按 digest 固定（`sha256:22ea23d6…dfe27c`），编译器版本 `arm-mingw32ce-gcc (ENLYZE) 9.3.0`。镜像为 `linux/amd64`，解压后约 1.75 GB，在 Apple Silicon 上经 Docker Desktop 的 x86 仿真运行。来源：[enlyze/ghcr-windows-ce-build-environment](https://github.com/enlyze/ghcr-windows-ce-build-environment)。

## 2. 编译

需要 Docker 与 Python 3。

```sh
sh tools/build.sh
shasum -a 256 build/*.exe
```

`build.sh` 的流程：

```mermaid
flowchart LR
    SRC["src/ (tar)"] -->|stdin| C["Docker: CeGCC 9.3.0<br/>linux/amd64"]
    C -->|stdout tar| B["build/*.exe"]
    B --> P["tools/pe_check.py"]
    P --> R["PASS / FAIL"]
```

设计要点：

| 要点 | 做法 | 原因 |
|---|---|---|
| 不挂载目录 | 源码经 tar 管道进容器，产物经 tar 管道写回 `build/` | 开发初期工程放在 TF 卡（`/Volumes` 下的 FAT32）上，Docker Desktop 默认不共享该路径；管道方式与工程位置无关 |
| 目标指令集 | `-march=armv4t -mthumb-interwork` | 与 OEM 程序的 ARMV4I ABI 对齐，不使用 ARMv5+ 指令 |
| 可复现 | `-Wl,--no-insert-timestamp`、`-s`、固定镜像 digest；`COPYFILE_DISABLE=1 tar --no-xattrs` 防止 macOS 扩展属性进入 tar | PE 时间戳和符号表是字节差异的主要来源 |
| 产物检查 | 构建结束自动运行 `pe_check.py` | 在部署前发现 Subsystem、Machine 或 DLL 依赖错误 |

完整编译参数：

```text
-O2 -s -march=armv4t -mthumb-interwork -Wall -Wno-unused-parameter -Wl,--no-insert-timestamp
```

已知链接告警：`ld` 提示部分对象 "supports interworking, whereas ... does not"。全部代码为 ARM 模式编译，没有 Thumb 调用，实车运行未见影响。

## 3. PE 兼容性校验

[`tools/pe_check.py`](../tools/pe_check.py) 的规则来自 OEM 程序画像（[PLATFORM_ANALYSIS.md §3](PLATFORM_ANALYSIS.md#3-oem-二进制分析)）：

| 检查 | 期望 | 不满足时的后果 |
|---|---|---|
| PE32（非 PE32+） | 是 | CE 加载器拒绝 |
| Machine | `0x1c0 ARM` 或 `0x1c2 THUMB` | 架构不符 |
| Subsystem | `9 WINDOWS_CE_GUI` | 非 CE 程序 |
| 导入 DLL | 只含 `coredll.dll`、`ws2.dll`、`mmtimer.dll`（OEM 程序已在用，车机上必然存在） | 缺 DLL 时进程无法启动 |
| ARMv5+ 指令字数 | 仅输出计数，不判定失败 | 用于确认产物是纯 ARMv4T |

导入名的额外核对：开发期间曾把各程序的导入函数名与 CE6 coredll 导出名表（[gweslab/cerf](https://github.com/gweslab/cerf) `coredll_byname.def`，1,999 项）逐一比对，全部存在。这一步没有写进脚本。

动态依赖不走导入表：`gpsapi.dll`、`ole32.dll`、`coredll!GetIdleTime` 由 `LoadLibrary` / `GetProcAddress` 在运行时取得，缺失时界面显示不可用，程序不会因此无法启动。

## 4. v0.3.2 构建产物

| 文件 | 大小（B） | SHA-256 |
|---|---|---|
| `Smart451-OS.exe` | 49,664 | `8a6195cca21dea80ada71c4ea5790dbb7302d1a94879ceb20e11a78985f19be7` |
| `Smart451-Probe.exe` | 37,376 | `e15e0671d4230f4cf2b9c99804b5dd37c58d6d2a859009bc021c83177292b481` |
| `Smart451-Diag.exe` | 13,824 | `93c1a92944c39e13d4319764a0699991e304b25a1e5aa34396710fb853a746cc` |
| `HelloWinCE.exe` | 6,144 | `99659c3c4757fc89b579b536f87feb8621fe198be7467112cb58490368da92e7` |

验证记录：

- 同一源码连续两次构建，SHA-256 一致。
- 工程从 TF 卡独立归档到本地目录后重新构建，四个程序与实车 TF 卡上运行的程序逐字节一致。
- 发布整理时只修改了 C 源码注释，没有重新构建；源码中未使用 `__LINE__`、`__FILE__`、`__DATE__` 等会受注释或时间影响的宏，预期产物不变（未实际复核）。

`tools/xref.py` 需要 `capstone`，建议装在临时 venv 中：

```sh
python3 -m venv .venv && .venv/bin/pip install capstone
.venv/bin/python tools/xref.py <file> str <text>
```

## 5. 部署

> 先完整备份 TF 卡。地图授权可能绑定这张卡（[PLATFORM_ANALYSIS.md §3.2](PLATFORM_ANALYSIS.md#32-凯立德导航包结构)），恢复时应在同一张卡上进行。

1. 在 TF 卡上创建 `Smart451-OS\build\`，复制 `build/Smart451-OS.exe`。可选：创建 `Smart451-OS\music\` 并放入 mp3。
2. **卡根目录不放任何新文件**。Shell 会读取卡根的 `Update.exe`、`Logo.bmp`、`Navigate7.exe`、`TestTxt.txt` 等文件名。
3. 在 macOS 上复制后运行 `dot_clean -m <card>`，清除 `._*` 文件。
4. 车机：设置 → 导航路径 → 浏览 → `Smart451-OS\build\Smart451-OS.exe`。按 NAVI 启动。
5. 熄火时让 Smart451-OS 停在前台，下次点火会自动进入。

TF 卡上的目录：

```text
\Storage Card\Smart451-OS\
├── build\Smart451-OS.exe        # 程序（Probe 可放在同一目录，"应用"页可启动它）
├── music\                       # 可选，扫描 2 层子目录
└── data\                        # 运行时生成
    ├── trip.txt                 # 4 个数：距离、行驶秒数、总秒数、最高速度
    ├── settings.txt             # night=, topmost=
    ├── s451.log                 # 超过 256 KB 轮换为 s451.old.log
    └── s451.old.log
```

程序根据 exe 所在目录定位工程目录：exe 在 `...\build\` 下时，`data\`、`music\` 取上一级目录（`main.c` `init_paths`）。

## 6. 恢复与卸载

| 情况 | 处理 |
|---|---|
| Smart451-OS 卡住 | 熄火再点火。若开机后再次进入且仍卡住，在原车设置里把导航路径改回原导航程序（如 `\Storage Card\NaviOne\NaviOne.exe`） |
| 不想自动启动 | 熄火前退出 Smart451-OS 或切回原车界面；或改回导航路径 |
| 完全卸载 | 改回导航路径，删除卡上的 `Smart451-OS\` |
| 原导航失效 | 卡上导航文件未被修改；用同一张卡的备份恢复 |

本项目的程序不修改车机内部 Flash、注册表、Bootloader 或 MCU。唯一的内部写入是 Shell 自己在用户修改导航路径时写的 `\StaticStore\I9\Navigator.ini`。
