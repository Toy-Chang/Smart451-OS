# Smart451-OS｜传统嵌入式车载信息系统现代化改造

> Legacy Embedded Infotainment Modernization — a software-only retrofit of a legacy **Windows CE 6.0** aftermarket head unit in a Smart Fortwo 451. A native C / Win32 / GDI HMI, **cross-compiled for ARMV4I on Apple Silicon**, runs alongside the untouched OEM shell, reuses the existing GPS, audio, Bluetooth and FM hardware through **OEM integration**, and was **validated on the real car**. No added hardware, no firmware change.

![C](https://img.shields.io/badge/C-Win32%20%2F%20GDI-A8B9CC) ![Windows CE](https://img.shields.io/badge/Windows%20CE-6.0-0078D6) ![ARM](https://img.shields.io/badge/ARM-ARMV4I-0091BD) ![CeGCC](https://img.shields.io/badge/CeGCC-9.3.0-555555) ![Docker](https://img.shields.io/badge/Docker-build%20env-2496ED) ![Python](https://img.shields.io/badge/Python-3%20tools-3776AB) ![Display](https://img.shields.io/badge/Display-800%C3%97480-6E6E6E)

## 1. Project Overview｜项目概述

Smart451-OS 是一个个人嵌入式工程实践项目，对象是本人车辆 Smart Fortwo 451 上的路畅（深圳路畅科技）后装车机。

项目最初的目标是在零新增硬件条件下实现原生 CarPlay。经过 TF 卡分析、PE 二进制分析、实车系统诊断后确认：CarPlay 依赖 Apple MFi 硬件认证，在该约束下不可行（[分析](docs/PLATFORM_ANALYSIS.md#9-原生-carplay-可行性评估)）。项目随后转为**应用层现代化**：保留原有 Windows CE、BSP、驱动和 OEM Shell，在其上开发自研 HMI。

**Smart451-OS 是项目名**。它是运行在 Windows CE 上的一个原生应用程序（HMI + Launcher），不是自研操作系统内核，没有修改 BSP 或驱动，也没有实现 CarPlay。

工作链路：

**平台识别 → 二进制兼容性分析 → 交叉编译工具链 → 只读诊断与探测工具 → OEM Shell 逆向分析 → 原生 HMI → OEM 功能集成 → 实车验证**

最终结果（v0.3.2，均为实车结果）：

- 点火后约 7.5 s 自动进入 Smart451-OS。只用原车自带的"导航路径"设置，不改注册表和系统文件。
- GPS 仪表（车速、方向、海拔）和行程统计。
- 本地 mp3 播放（DirectShow）。
- 在 Smart451-OS 界面内遥控原车蓝牙音乐（上一首 / 播放暂停 / 下一首）和 FM（搜台、频率、预设、波段）。
- 随时切回原车界面，再按 NAVI 回到 Smart451-OS。

测试范围是几次短时间实车运行（单次最长约 9 分钟），不代表长期稳定性，详见 [§9](#9-on-device-testing实车测试与验证)。

## 2. Highlights｜项目亮点

| # | 亮点 | 一句话说明 |
| --- | --- | --- |
| 1 | 分级标注的平台识别 | 从 PE Header、导入表、注册表、驱动名逐步确认 OS 版本、ABI、厂商和平台；每条结论标注 Confirmed / Inferred / Unknown / Blocked |
| 2 | Apple Silicon → WinCE ARM 交叉编译 | Docker 化 CeGCC 9.3.0，tar 管道输入输出，镜像按 digest 固定，产物逐字节可复现 |
| 3 | 部署前二进制校验 | 自写纯标准库 PE 解析器，按 OEM 程序画像检查 Machine、Subsystem、DLL 依赖 |
| 4 | 只依赖 coredll 的原生 HMI | C + Win32 + GDI，导入表只有 `coredll.dll`；GPS、DirectShow 在运行时动态加载，缺失时降级显示 |
| 5 | 单 GUI 线程 + 工作线程 | UI、GPS、媒体三个线程；工作线程只通过临界区共享状态和 `PostMessage` 通知 UI |
| 6 | 数据真实性规则 | 屏幕上的值只来自实际接口；无定位时显示 `--` 和原因，从不显示假的 0 km/h |
| 7 | 经 OEM 界面控制蓝牙 / FM | 不调用私有驱动和蓝牙协议栈，向 OEM Shell 自己的窗口投递点击消息，由 Shell 执行 |
| 8 | 复用 OEM 的自启动行为 | 发现 Shell 会恢复断电前在前台的导航程序，把导航路径指向 Smart451-OS 即实现开机自启 |
| 9 | 只读探测工具 | Probe 13 项检测，每项独立线程带超时，不发 IOCTL、不写注册表、不打开导航使用的 GPS 串口 |
| 10 | 实车问题驱动修改 | Diag 被 Shell 结束 → 先建窗口；模拟触摸会切屏 → 只用消息方式；macOS `._*` 文件 → 扫描过滤 |
| 11 | 隐私边界 | 行程只存 4 个统计数字，不写坐标；Smart451-OS 日志不写位置；OEM 副本、截图、原始日志不入仓库 |

## 3. Hardware & Platform｜硬件与运行平台

| 项 | 值 | 状态 |
| --- | --- | --- |
| 车辆 | Smart Fortwo 451 | — |
| 车机 | 路畅（Shenzhen Roadrover Technology）后装车机，PRIMA 方案，平台名 `TT4X0BD` | Confirmed（注册表） |
| OS | Windows CE 6.0 build 3122 | Confirmed |
| 应用 ABI | ARMV4I（ARMv4T + Thumb interworking） | Confirmed |
| SoC | SiRF / CSR atlas / Prima 系，ARM11 世代 | Inferred（驱动命名、版本串） |
| 内存 | OS 可见约 92.8 MiB；空闲 42–57 MB（凯立德在后台时约 10 MB） | Confirmed |
| 显示 / 输入 | 800×480，16 bpp，电阻触摸屏 | Confirmed |
| OEM Shell | `\StaticStore\I9\Manager.exe` 2.86.5，主窗口类 `Roadrover Manager` | Confirmed |
| GPS | GPS Intermediate Driver（`gpsapi.dll`）；原始口 `COM8:` 留给 Shell 和导航 | Confirmed |
| 蓝牙 | CSR BlueCore05，经 UART / BCSP 由 `Manager.exe` 内置的 Anwsoft 协议栈管理 | Confirmed（字符串） |
| 收音机 | `RDO1:`（`radio.dll`），由 `Manager.exe` 打开和控制 | Confirmed |
| 音频 | `waveOut` ×2，Wolfson WM8758 codec，DirectShow + VisualOn 解码器 | Confirmed |
| 存储 | TF 卡 FAT32，车机路径 `\Storage Card` | Confirmed |
| 开发主机 | Apple Silicon Mac，Docker（`linux/amd64` 镜像） | — |

具体 CPU 核型和主频没有直接证据，`GetSystemInfo` 只返回通用值。分析过程见 [docs/PLATFORM_ANALYSIS.md](docs/PLATFORM_ANALYSIS.md)。

## 4. Architecture｜系统架构

### 4.1 系统组成

Smart451-OS 和原有软件并行运行。下图中只有 `Smart451-OS.exe` 是本项目的代码，其余均为车机原有组件，本项目没有修改。

```mermaid
flowchart TB
    subgraph CE["Windows CE 6.0 · RoadRover TT4X0BD（原有，未修改）"]
        direction TB
        subgraph OEM["OEM Shell · Manager.exe"]
            MGR["Roadrover Manager<br/>主界面"]
            BTW["CISWnd<br/>CIS Bluetooth"]
            FMW["CISWnd<br/>RADIO（标题末尾有空格）"]
            ANW["Anwsoft BT stack<br/>BCSP over UART"]
        end
        GPSID["GPS Intermediate Driver<br/>gpsapi.dll · COM1: 多路复用"]
        DS["DirectShow quartz.dll<br/>VisualOn 解码器"]
        WAV["waveOut · WM8758"]
        RDO["RDO1: radio.dll"]
        BC["BlueCore05"]
        GPSHW["COM8: GPS 模块"]
    end

    subgraph APP["Smart451-OS.exe（本项目）"]
        direction TB
        UI["UI 线程<br/>main.c · ui.c"]
        GT["GPS 线程<br/>gps.c"]
        MT["媒体线程<br/>media.c"]
        OC["oem.c"]
    end

    TF[("TF 卡<br/>Smart451-OS/data · music")]

    GT -->|GPSGetPosition| GPSID --> GPSHW
    MT -->|RenderFile| DS --> WAV
    OC -->|"PostMessage 点击"| BTW
    OC -->|"PostMessage 点击"| FMW
    BTW --> ANW --> BC
    FMW --> RDO
    UI -->|"SetForegroundWindow"| MGR
    UI --> OC
    UI -->|"trip.txt / settings.txt / s451.log"| TF
    MT -->|"扫描 mp3 / wma / wav"| TF
```

### 4.2 启动与单实例

```mermaid
sequenceDiagram
    participant K as CE 内核 / HKLM\init
    participant M as Manager.exe
    participant N as Navigator.ini
    participant S as Smart451-OS.exe

    K->>K: device.dll → gwes.dll → start.exe → Gpsmc.exe
    K->>M: start.exe 拉起 Shell（Inferred）
    M->>N: 读取导航程序路径
    alt 熄火前导航程序在前台
        M->>S: 自动启动（点火后约 7.5 s）
    else 其他情况
        M->>M: 显示原车主界面，用户按 NAVI 时启动
    end
    S->>S: CreateMutex("Smart451-OS.single")
    alt 已有实例在后台
        S->>S: 向旧实例 PostMessage(WM_S451_SHOW) 后退出
    else 首个实例
        S->>S: 创建全屏窗口 → 双缓冲 → GPS / 媒体线程 → 1 Hz 定时器
    end
```

`Navigator.ini` 位于 `\StaticStore\I9\`，由 Shell 在用户修改"导航路径"时自己写入。Smart451-OS 不写这个文件。

### 4.3 线程与数据流

```mermaid
flowchart LR
    subgraph G["GPS 线程"]
        G1["GPSGetPosition<br/>每秒 1 次"] --> G2["有效性判断<br/>fix / UTC 停滞 / 3D"]
    end
    subgraph U["UI 线程"]
        W["WndProc"]
        T1["WM_TIMER 1 Hz<br/>sys_sample · trip_on_second · trip_save"]
        R["render → 后备缓冲 → BitBlt"]
        A["action()"]
    end
    subgraph M["媒体线程"]
        Q["线程消息队列<br/>MC_PLAY / MC_NEXT ..."]
        D["DirectShow graph"]
        E["每 200 ms 取事件与进度"]
    end

    G2 -->|"临界区写 GpsState<br/>PostMessage WM_S451_GPS"| W
    W -->|"trip_on_gps"| R
    T1 --> R
    A -->|"PostThreadMessage"| Q --> D
    E -->|"PostMessage WM_S451_MEDIA"| W
    T1 -->|"最多每分钟 1 次"| F[("data/trip.txt")]
```

## 5. Core Design｜核心技术设计

> 格式：**实际场景 → 技术机制 → 工程价值 → 取舍与边界**。代码片段摘自仓库，省略部分用 `...` 标注。

### 5.1 平台识别与二进制兼容性分析

- **场景**：车机没有 SDK、文档和型号资料，唯一可用的输入是 TF 卡上的 OEM 程序。必须先知道"能跑什么样的程序"。
- **机制**：用自写的 [`tools/pe_scan.py`](tools/pe_scan.py)（只用 Python 标准库）解析 OEM 程序的 PE Header、Section、导入导出和字符串。结论：全部为 PE32、Machine `ARM` / `THUMB`、Subsystem `WINDOWS_CE_GUI (9)`、无签名目录；系统依赖以 `coredll.dll` 为主（导航 DLL 另导入 `ws2.dll`、`mmtimer.dll`）；调试信息中的构建配置名为 `ARMV4IDbg`。CE 的具体版本无法从 `SubsystemVersion` 判断（它只代表 SDK 下限），所以留到实车上用 `GetVersionEx` 确认。
- **价值**：在不运行任何程序、不改车机的前提下确定了编译目标（ARMV4I、CE GUI、只依赖 coredll），也确认加载器不校验签名。
- **边界**：静态分析只能回答"格式"问题。CPU 核型、驱动接口、Shell 行为都必须靠实车工具补齐（[§5.14](#514-只读探测工具与实车验证方法)）。

### 5.2 Apple Silicon 到 Windows CE ARM 的交叉编译

- **场景**：开发机是 Apple Silicon Mac。Apple clang 指定 ARM Windows 目标时仍输出 ARMv7 Thumb-2 代码，不符合车机的 ARMV4I ABI。
- **机制**：使用 Docker 化的 CeGCC 9.3.0（`arm-mingw32ce`），镜像按 digest 固定。源码以 tar 流进入容器，产物以 tar 流写回，不挂载任何目录。

```sh
# tools/build.sh
CFLAGS="-O2 -s -march=armv4t -mthumb-interwork -Wall -Wno-unused-parameter -Wl,--no-insert-timestamp"
COPYFILE_DISABLE=1 tar --no-xattrs -C "$HERE" -cf - src | docker run --rm -i --platform linux/amd64 "$IMG" sh -c "
  ...
  arm-mingw32ce-gcc $CFLAGS -Isrc/os -o Smart451-OS.exe src/os/main.c src/os/ui.c ... src/os/oem.c >&2
  tar -cf - HelloWinCE.exe Smart451-Diag.exe Smart451-Probe.exe Smart451-OS.exe" | tar -C "$HERE/build" -xf -
```

- **价值**：开发早期工程直接放在 TF 卡（`/Volumes` 下的 FAT32）上，Docker Desktop 默认不共享该路径，tar 管道绕开了这个问题。`--no-insert-timestamp`、`-s` 和固定镜像让同一源码产出相同字节，可以确认车上运行的程序来自哪份源码。
- **取舍**：`linux/amd64` 镜像在 Apple Silicon 上经仿真运行，编译慢一些；换来的是不需要 Windows 虚拟机和 VS2008 + CE SDK。

### 5.3 PE Header、Subsystem 与 DLL 依赖校验

- **场景**：车机上缺一个导入函数或 DLL，程序会直接无法启动，而且没有错误输出可看。每次上车测试成本很高，问题要在 Mac 上提前发现。
- **机制**：[`tools/pe_check.py`](tools/pe_check.py) 按 OEM 程序画像检查每个产物，`build.sh` 结束时自动运行。

```python
# tools/pe_check.py
KNOWN = {"coredll.dll", "ws2.dll", "mmtimer.dll"}   # DLLs that OEM binaries on this unit already import
...
res = [
    ("PE32", not pe.plus),
    ("Machine ARM/THUMB", pe.machine in (0x1C0, 0x1C2)),
    ("Subsystem WINDOWS_CE_GUI", pe.subsys == 9),
    ("Imports only known DLLs", set(imps) <= KNOWN),
]
```

- **价值**：DLL 白名单只包含 OEM 程序已经在用的 DLL，因此"车机上一定存在"是有证据的。脚本还统计 ARM 代码段中的 ARMv5+ 指令字数，用来确认产物是纯 ARMv4T。
- **边界**：DLL 级检查不覆盖函数级缺失。开发中曾把导入函数名与公开的 CE6 coredll 导出名表逐一比对，这一步没有写进脚本。非 coredll 的依赖（`gpsapi.dll`、`ole32.dll`）全部改为运行时 `LoadLibrary`，不进入导入表。

### 5.4 原生 HMI：单 GUI 线程、GDI 双缓冲与帧内命中区域

- **场景**：800×480 的 CE 6.0 GDI，没有 UI 框架可用；CE 的 GDI 是子集（没有 `MoveTo` / `LineTo` / `Arc`）。
- **机制**：
  - 每次重绘把状态栏、页面、底部导航整帧画到一张与屏幕兼容的后备位图，再一次 `BitBlt` 到窗口；`WM_ERASEBKGND` 直接返回，避免闪烁。
  - 线段用 `Polyline`，圆弧用点列近似；图标全部由代码绘制，不带位图资源（[`src/os/ui.c`](src/os/ui.c)）。
  - 点击区域在绘制时登记：每个按钮在画出来的同一帧调用 `hit_add`，触摸时 `hit_find` 从后往前查找，后画的在上层。界面和命中区域不会不一致。
  - 页面切换时，新页面先画进第二张缓冲，内容区做 5 帧横向滑动，状态栏和导航栏不动。

```c
/* src/os/ui.c */
void ui_button(HDC dc, int id, int x, int y, int w, int h, const WCHAR *label, int icon, int style) {
    ...
    ui_card(dc, x, y, w, h, bg);
    ...
    if (style != BS_DISABLED) hit_add(id, x, y, w, h);   /* disabled buttons register no touch target */
}
```

- **价值**：没有控件树和布局引擎，每帧由 `render` 按当前状态整体重画。禁用状态、二次确认文字都在绘制时决定，不需要单独维护控件状态。
- **取舍**：每次整帧重绘，画刷、画笔在每次调用时创建和释放，实现简单但不是最省的。实测全屏 `BitBlt` 基准约 450 次/秒（GDI 吞吐量基准，不是屏幕实际刷新帧率），而界面只按 1 Hz 定时器和事件重绘，这部分开销可以接受。

### 5.5 800×480 触摸交互

- **场景**：车载电阻屏，行驶中操作，误触代价高。Probe 测得拖动时 move 事件只有 6–21 Hz。
- **机制**：
  - 按下时只高亮，松手时手指仍在**同一个**按钮上才执行。
  - 重置行程、退出、打开原车蓝牙页需要 3 秒内点两次，第一次点击后按钮变色并改为"再点一次确认"。
  - 底部导航 6 格，每格 133×76 px；主要功能按钮高 72–160 px；不使用拖动和滑动列表，音乐列表用翻页按钮。

```c
/* src/os/main.c */
case WM_LBUTTONDOWN: g_pressed = hit_find(x, y); if (g_pressed >= 0) { repaint(); UpdateWindow(h); } return 0;
case WM_LBUTTONUP: { int id = hit_find(x, y), p = g_pressed; g_pressed = -1;
    if (id >= 0 && id == p) action(id); else repaint(); return 0; }
```

- **边界**：布局按 800×480 写死（`SCR_W` / `SCR_H`），没有做分辨率自适应。

### 5.6 GPS 数据采集与有效性处理

- **场景**：凯立德导航和 OEM Shell 使用原始 GPS 口 `COM8:`。直接打开它可能和导航争用设备。
- **机制**：通过系统的 GPS Intermediate Driver（`gpsapi.dll`）读取，库在 GPS 线程中 `LoadLibrary`，缺失时状态栏显示"GPS 无设备"。有效性规则：

| 规则 | 实现（[`src/os/gps.c`](src/os/gps.c)） |
| --- | --- |
| 定位有效 | 调用成功 + 经纬度字段有效 + `FixQuality ≥ 1` + `FixType ≥ 1` |
| 定位停滞 | GPSID 可能一直返回最后一次定位；UTC 秒连续 3 次不变则视为失去定位 |
| 海拔 | 仅 3D 定位时显示 |
| 方向 | 车速 ≥ 3 km/h 才显示（低速时 GPS 航向不可靠） |
| 单位 | `flSpeed` 为节，换算为 km/h ×10 的整数保存 |

```c
/* GPSID may keep returning the last fix: if the UTC second stops moving for 3 samples, treat as lost. */
if (g.fix && (p.dwValidFields & V_UTC)) {
    if (p.stUTCTime.wSecond == last.wSecond && p.stUTCTime.wMinute == last.wMinute) same++; else same = 0;
    last = p.stUTCTime;
    if (same >= 3) g.fix = 0;
}
```

- **价值**：没有定位时，车速显示 `--` 和原因（"无 GPS 定位，车速不可用"），不会显示 0 km/h。
- **边界**：经纬度只保存在内存中，用于行程计算。`GPSPOS` 结构按 `gpsapi.h` 的 GPS_VERSION_1 布局手写，已在本机验证，其他 CE 版本未验证。

### 5.7 行程统计

- **场景**：用 GPS 点累加里程，静止时的定位漂移和偶发跳点会让里程虚增。
- **机制**（[`src/os/trip.c`](src/os/trip.c)）：两次定位之间的距离只在以下条件同时满足时累加：有定位、HDOP ≤ 5.0、车速 ≥ 3 km/h、间隔 0.5–5 s、隐含速度 ≤ 70 m/s。距离用球面公式计算，不足 1 米的余数保留到下一次。
- **价值**：TF 卡上的 `data\trip.txt` 只有 4 个数字（距离、行驶秒数、总秒数、最高速度），不保存坐标或轨迹。写卡最多每分钟一次，切回原车和退出时立即写。
- **边界**：只做过短距离测试（约 0.4 km），里程和 OBD / 仪表的对比没有做。

### 5.8 本地音频与媒体扫描

- **场景**：车机有 DirectShow 和 VisualOn 解码器，但 CeGCC 的 `strmif.h` 不完整；同时希望程序导入表仍只有 `coredll.dll`。
- **机制**（[`src/os/media.c`](src/os/media.c)）：
  - 媒体线程运行时加载 `ole32.dll`，取 `CoInitializeEx` / `CoCreateInstance`，创建 FilterGraph，`RenderFile` + `Run`。
  - 只为用到的方法手写了 COM vtable 结构，槽位顺序按 Windows SDK 头文件排列。
  - UI 线程用 `PostThreadMessage` 发命令（播放、暂停、上一首、下一首），媒体线程每 200 ms 取一次 DirectShow 事件和播放进度，播完自动下一首。
  - 扫描 TF 卡 `Smart451-OS\music\` 和 `\USB Disk`（各 2 层子目录），最多 200 首；路径表约 104 KB，一次性分配。
  - 切到蓝牙或 FM 音源、切回原车时，暂停本地音乐，避免混音。
- **价值**：DirectShow 的加载、阻塞调用全部在工作线程，UI 线程不会被卡住；缺少 ole32 或 FilterGraph 时显示"DirectShow 不可用"和 HRESULT，而不是无法启动。
- **边界**：实车只验证了 mp3（TF 卡）；wma、wav 和 U 盘来源未测试。

### 5.9 macOS AppleDouble 隐藏文件过滤

- **场景**：在 macOS 上往 FAT32 卡复制文件时，系统会为每个文件生成 `._<文件名>` 元数据文件。v0.3.1 实车测试中，`._<歌名>.mp3` 被当成歌曲，播放失败 `hr=0x8004022f`。
- **机制**：扫描时跳过 `._` 开头的文件。部署流程同时用 `dot_clean -m` 清理卡上已有的 `._*` 文件。

```c
/* src/os/media.c */
static int is_audio(const WCHAR *n) {
    const WCHAR *e = wcsrchr(n, L'.');
    if (n[0] == L'.' && n[1] == L'_') return 0;   /* macOS "._name" metadata file, not audio (v0.3.1 car test) */
    return e && (!_wcsicmp(e, L".mp3") || !_wcsicmp(e, L".wma") || !_wcsicmp(e, L".wav"));
}
```

- **价值**：程序侧过滤和部署侧清理两道处理，即使用户忘记 `dot_clean`，播放列表也不受影响。v0.3.2 实车确认扫描结果正确。

### 5.10 与 OEM Shell 共存及窗口生命周期

- **场景**：Smart451-OS 由 Shell 当作"导航程序"启动。Shell 管理着蓝牙、FM、来电等功能，必须继续运行。
- **机制**：

| 问题 | 做法 | 依据 |
| --- | --- | --- |
| Shell 会结束没有窗口的导航进程 | 启动后先创建全屏窗口，再启动其他模块 | Diag v0.1 无窗口时被反复结束，v0.2 有窗口后完整运行 |
| 来电等 Shell 弹窗 | 默认不置顶（`WS_EX_TOPMOST` 关），设置页可开启 | 避免挡住 Shell 的弹窗（Inferred 风险） |
| 返回原车 | 暂停本地音乐、保存行程、`ShowWindow(SW_HIDE)`、`SetForegroundWindow(Roadrover Manager)` | Probe Switch：隐藏 10 s 不被结束 |
| 再次按 NAVI | 命名互斥量检测到已有实例，新进程通知旧实例显示后退出 | `WM_S451_SHOW` |
| 隐藏期间 | GPS 线程和行程统计继续运行 | — |

```c
/* src/os/main.c */
mx = CreateMutex(NULL, FALSE, L"Smart451-OS.single");
if (mx && GetLastError() == ERROR_ALREADY_EXISTS) {        /* NAVI pressed while we run hidden */
    HWND other = FindWindow(L"Smart451OS", NULL);
    if (other) { PostMessage(other, WM_S451_SHOW, 0, 0); SetForegroundWindow(other); }
    return 0;
}
```

- **价值**：用户随时可以回到完整的原车功能，Smart451-OS 的问题不会让原车功能失效。

### 5.11 蓝牙音乐与 FM 控制

- **场景**：蓝牙协议栈（Anwsoft + BCSP）编译在 `Manager.exe` 内部，蓝牙串口由它打开；收音机驱动 `RDO1:` 的 IOCTL 协议私有，`radio.dll` 在 ROM 中无法复制分析。直接控制不可行（[分析](docs/PLATFORM_ANALYSIS.md#6-oem-shellmanagerexe分析)）。
- **机制**：用 Probe 截取原车蓝牙页和收音机页，得到窗口类名、标题和按钮坐标。Smart451-OS 在自己的界面上提供同样的按钮，按下时向 Shell 窗口投递一对鼠标消息，Shell 按自己的逻辑执行。

```c
/* src/os/oem.c */
#define W_BT    L"CIS Bluetooth"
#define W_RADIO L"RADIO "          /* exact title, including the trailing space */
...
w = FindWindow(L"CISWnd", k->title);
if (!w) { s_log("oem %s: window \"%s\" missing", k->name, u8(k->title)); return -1; }
pt.x = k->x; pt.y = k->y; ScreenToClient(w, &pt);
lp = MAKELPARAM(pt.x, pt.y);
r1 = PostMessage(w, WM_LBUTTONDOWN, MK_LBUTTON, lp);
r2 = PostMessage(w, WM_LBUTTONUP, 0, lp);
```

```mermaid
sequenceDiagram
    actor U as 用户
    participant S as Smart451-OS
    participant W as CISWnd RADIO 窗口
    participant M as Manager.exe 内部逻辑
    participant R as RDO1: 收音机

    U->>S: 点击"预设 3"
    S->>S: FindWindow("CISWnd", "RADIO ")
    alt 窗口存在
        S->>W: PostMessage WM_LBUTTONDOWN / UP (500,225)
        W->>M: Shell 按自己的按钮处理
        M->>R: 切换到预设频率
        S->>S: 提示"已发送给原车"，屏幕不切换
    else 窗口不存在
        S->>S: 按钮置灰，提示先打开原车收音机
    end
```

- **价值**：没有调用任何私有驱动接口，没有发送自定义消息编号，不会让 Shell 和 Smart451-OS 对设备状态的认识不一致。实车验证：蓝牙上一首 / 播放暂停 / 下一首、FM 频率 ±、搜台、预设 1–8、波段切换都由原车实际执行，屏幕停留在 Smart451-OS。
- **取舍**：v0.3.0 同时实现了"模拟触摸"（把 Shell 窗口置前后 `mouse_event`），实车上会切屏，v0.3.1 删除。界面上不放"自动搜台"，因为它很可能覆盖已存的预设。
- **边界**：
  - 收音机窗口只在原车收音机页打开时存在；蓝牙窗口在开机后第一次进入蓝牙页时创建。窗口不存在时按钮置灰。
  - 坐标取自皮肤"黑橙"的截图，换皮肤或 Shell 版本可能失效。
  - 只能控制，读不到歌名和当前频率（Shell 自绘，没有子窗口文本）。

### 5.12 开机自动启动与恢复

- **场景**：希望点火后直接进入 Smart451-OS，但修改注册表 `HKLM\init` 或 Shell 配置都要写内部 Flash，改坏的恢复手段不确定。
- **机制**：实车观察到 Shell 会恢复断电前在前台的导航程序。导航路径已指向 Smart451-OS，所以只要熄火时它在前台，下次点火约 7.5 s 后会自动进入。日志中的启动时间来自 `GetTickCount`（开机后毫秒数），v0.2.0、v0.3.1、v0.3.2 都观察到。
- **价值**：自启动复用 Shell 已有行为，没有改注册表或 Shell 配置文件；关闭自启只需熄火前切回原车界面。
- **恢复设计**：
  - 程序不做看门狗或崩溃自重启，避免开机循环。
  - 最坏情况下熄火重启；若重启后仍进入且卡住，在原车设置里把导航路径改回原导航程序即可。
  - 原导航文件、`Shell.ini`、`maplaunch.ini` 均未修改，测试前后哈希一致。
- **边界**：Shell 为什么这样做（`CONFIG.INI` 中的 `acc_not_save_navi` 键默认未设置）是推断，没有反汇编确认。

### 5.13 有限内存与 CPU 下的资源管理

| 资源 | 做法 |
| --- | --- |
| 图形内存 | 两张 800×480×16 bpp 后备位图，约 1.5 MB；7 个字体在启动时创建 |
| 媒体路径表 | 200 × `MAX_PATH` 宽字符，约 104 KB，一次分配 |
| CPU | 无动画时只有 1 Hz 定时重绘 + GPS 每秒 1 次 + 媒体线程每 200 ms 检查一次；GPS / 媒体事件只在相关页面可见时触发重绘；隐藏时不重绘 |
| CPU 占用测量 | `coredll!GetIdleTime` 差值，状态栏显示 |
| TF 卡写入 | `trip.txt` 最多每分钟 1 次；`s451.log` 每分钟 1 行性能记录（空闲内存、CPU、GPS 计数），超过 256 KB 轮换 |
| 线程 | UI、GPS、媒体常驻，测试音临时线程 |

实测（v0.3.2）：CPU 3%–25%，空闲内存 42–57 MB。凯立德在后台运行时系统空闲内存会降到约 10 MB，这是 Smart451-OS 和导航同时运行的主要风险。Smart451-OS 进程自身的常驻内存没有单独测量。

### 5.14 只读探测工具与实车验证方法

- **场景**：每个设计决定都需要实车证据，但测试时不能让车机进入异常状态。
- **机制**：先后开发了三个工具，逐步扩大探测范围：

| 工具 | 回答的问题 |
| --- | --- |
| HelloWinCE | 工具链产物能否加载？CE 版本、分辨率是多少？ |
| Smart451-Diag | 进程、窗口、驱动、注册表、存储根、音频设备有哪些？ |
| Smart451-Probe | GPS、音频、触摸、显示性能实际如何？Shell 窗口结构是什么？隐藏后会不会被结束？ |

  Probe 每项检测在独立线程中运行，UI 线程等待超时，超时项标 `TIMEOUT` 后继续；日志先进内存缓冲，每项结束才写卡。源码头部写明约束：不发 IOCTL、不写串口、不写注册表、不打开 `COM8:`。
- **价值**：Shell 结束无窗口进程、`RADIO ` 窗口的生命周期、蓝牙页按钮坐标、自启动行为，都是这套工具在实车上找到的。每轮测试有书面清单，前后比对 TF 卡关键文件哈希。
- **边界**：Probe 的 OemCopy 和截图功能会把 OEM 文件和含个人信息的截图写到 TF 卡，这些产物不应公开（`.gitignore` 已排除）。

### 5.15 可复现构建与二进制一致性

- 同一源码连续两次构建，SHA-256 一致。
- 工程从 TF 卡归档到本地目录后重新构建，四个程序与车上运行的程序逐字节一致。
- v0.3.2 的大小与哈希见 [docs/BUILD_AND_DEPLOY.md §4](docs/BUILD_AND_DEPLOY.md#4-v032-构建产物)。

## 6. Feature Overview｜功能概览

| 底部导航 | 内容 | 数据来源 |
| --- | --- | --- |
| 仪表 | 车速（大字 + 0–160 km/h 速度条）、最高速度、罗盘与方向、海拔、本次里程 | GPSID |
| 行程 | 里程、平均速度（只算行驶时间）、最高速度、行驶时间、总时长、重置 | `trip.c` |
| 音乐 | 本地音乐：列表（每页 4 首）、播放 / 暂停 / 上一首 / 下一首 / 停止、进度<br/>蓝牙音乐：上一首 / 播放暂停 / 下一首、打开原车蓝牙<br/>FM：向上 / 向下搜、频率 ±、预设 1–8、FM1–FM4 / AM、打开原车收音机 | DirectShow；OEM Shell |
| 应用 | 原车主界面、凯立德导航、原车蓝牙页、硬件检测 Probe、音频测试、退出 | `CreateProcess`、窗口切换 |
| 设置 | 系统版本、内存、CPU、运行时间、TF 卡、USB、GPS 详情与采样数、音频测试结果；夜间模式、窗口置顶、测试音、退出 | `sys.c`、GPSID |
| 原车 | 隐藏 Smart451-OS，显示原车界面 | `SetForegroundWindow` |

状态栏：时间、日期、GPS 状态（无设备 / 搜星中 / 2D·3D + 卫星数）、USB、CPU 占用。

主题：日间为深灰底、白字、蓝色强调；夜间为近黑底、灰字、琥珀色强调，降低眩光。中文用 SimSun，数字用 Arial Bold，均为车机自带字体。

## 7. Tech Stack｜技术栈

| 层 | 技术 |
| --- | --- |
| 目标平台 | Windows CE 6.0，ARMV4I，800×480 |
| 语言 / API | C、Win32 / WinCE API、GDI |
| 系统组件 | `coredll.dll`（含 `waveOut`，静态导入）；GPS Intermediate Driver（`gpsapi.dll`）、COM / DirectShow（`ole32.dll`、`quartz.dll`），运行时加载 |
| 编译 | CeGCC 9.3.0（`arm-mingw32ce-gcc`），Docker `linux/amd64` 镜像 |
| 开发主机 | macOS，Apple Silicon |
| 分析工具 | Python 3：自写 PE 解析器、PE 兼容性检查、文件清单；capstone（ARM / Thumb 反汇编，临时 venv） |
| 实车工具 | HelloWinCE、Smart451-Diag、Smart451-Probe（均为本项目自研） |

## 8. Quick Start｜编译与部署

### 8.1 编译

需要 Docker 和 Python 3。首次运行会拉取约 1.75 GB（解压后）的构建镜像。

```sh
sh tools/build.sh                 # 输出 build/*.exe，并自动运行 PE 检查
shasum -a 256 build/*.exe         # 与 docs/BUILD_AND_DEPLOY.md 中的哈希比对
```

### 8.2 部署

1. 完整备份 TF 卡。
2. 在 TF 卡上创建 `Smart451-OS\build\`，放入 `Smart451-OS.exe`；可选创建 `Smart451-OS\music\` 放 mp3。
3. **卡根目录不放任何新文件**（Shell 会读取卡根的 `Update.exe`、`Logo.bmp` 等文件名）。
4. macOS 上复制完成后运行 `dot_clean -m <卡挂载点>`。
5. 车机：设置 → 导航路径 → 选择 `Smart451-OS\build\Smart451-OS.exe`，按 NAVI。

### 8.3 恢复

| 情况 | 处理 |
| --- | --- |
| 程序卡住 | 熄火重启；仍卡住则在原车设置里把导航路径改回原导航程序 |
| 关闭自启 | 熄火前切回原车界面或退出 Smart451-OS |
| 卸载 | 改回导航路径，删除卡上的 `Smart451-OS\` |

完整说明见 [docs/BUILD_AND_DEPLOY.md](docs/BUILD_AND_DEPLOY.md)。

## 9. On-device Testing｜实车测试与验证

v0.3.2 实车结果：

| 测试项 | 结果 |
| --- | --- |
| 开机自动启动 | 点火后约 7.5 s 进入 |
| 全屏 HMI、触摸 | 正常 |
| GPS 车速 / 方向 / 海拔 | 正常 |
| 本地音乐播放（mp3） | 正常 |
| 蓝牙播放、暂停、下一首 | 正常 |
| FM 预设台控制 | 正常 |
| macOS AppleDouble 文件过滤 | 正常 |
| CPU 占用 | 3%–25% |
| 空闲内存 | 42–57 MB |
| v0.3.2 单次运行 | 约 7.5 分钟无崩溃 |
| 历史最长单次运行 | 约 9 分钟 |
| USB 设备读取 | 未验证 |
| 30 分钟以上连续运行 | 未验证 |

各阶段的测试方法、日志统计和问题记录见 [docs/TEST_REPORT.md](docs/TEST_REPORT.md)。

几个实车发现直接改变了设计：

| 发现 | 改动 |
| --- | --- |
| Diag v0.1 没有窗口，24 次运行全部被中途结束 | 所有程序启动后先建窗口 |
| 模拟触摸遥控会把屏幕切到原车页面 | 只保留 `PostMessage` 方式 |
| 原车收音机窗口只在收音机页打开时存在 | 窗口不存在时按钮置灰，并提供"打开原车收音机" |
| `._*.mp3` 被当成歌曲 | 扫描时过滤 |
| 凯立德在后台时空闲内存约 10 MB | 记为已知风险 |

## 10. Interview Highlights｜面试要点

**Q1. 为什么保留 Windows CE，而不是刷 Linux 或 Android？**
车机没有公开的 BSP、Bootloader 资料和驱动源码。刷系统意味着要自己解决显示、触摸、音频、GPS、蓝牙、收音机的驱动，而且一旦失败车机可能无法恢复。保留 CE 后，这些硬件都已经有可用的驱动和 OEM 实现，项目风险集中在应用层，任何问题熄火重启即可恢复。代价是只能用 CE 6.0 的 API 和 GDI，界面能力有限。

**Q2. 如何在 Apple Silicon 上编译 ARM WinCE 程序？**
Apple clang 指定 ARM Windows 目标时输出的是 ARMv7 Thumb-2 代码，不符合车机的 ARMV4I ABI，而且本机没有 `lld-link`。最终用 Docker 运行 CeGCC 9.3.0 镜像，源码和产物通过 tar 管道进出容器。镜像按 digest 固定，链接时不写时间戳，同一源码的产物逐字节一致。

**Q3. ARMV4I 和实际 CPU 的指令集是什么关系？**
ARMV4I 是 Windows CE 对"ARMv4T 指令集 + Thumb interworking"这一应用 ABI 的叫法，是编译目标，不是 CPU 型号。车机 CPU 推断为 ARM11 世代，可以向下兼容执行 ARMv4T 代码。由于 CPU 型号没有直接证据，编译目标对齐 OEM 程序已经在用的 ARMV4I，用 `-march=armv4t`，`pe_check.py` 统计 ARMv5+ 指令字数作为辅助确认。

**Q4. 为什么保留原有的 `Manager.exe`，而不是替换它？**
蓝牙协议栈和收音机控制都在 `Manager.exe` 内部，替换它会直接失去蓝牙和 FM。蓝牙电话等功能也由它处理。保留它，Smart451-OS 只是 Shell 眼中的"导航程序"，任何时候都能回到原车界面。代价是一部分功能只能通过 Shell 间接实现。

**Q5. 如何跨进程控制蓝牙音乐和 FM？**
先用 Probe 截取原车页面，得到窗口类 `CISWnd`、标题 `CIS Bluetooth` / `RADIO `（末尾有空格）和按钮坐标。Smart451-OS 用 `FindWindow` 找到窗口，向它 `PostMessage` 一对 `WM_LBUTTONDOWN` / `WM_LBUTTONUP`，Shell 当作用户点击处理。这样不需要知道私有 IOCTL 或蓝牙协议，Shell 的内部状态也始终一致。曾试过把窗口置前后用 `mouse_event` 模拟触摸，实车会切屏，已删除。

**Q6. 这种方式的风险是什么？**
它依赖三个 OEM 实现细节：窗口类名和标题、按钮坐标、窗口的生命周期。换皮肤或升级 Shell 可能失效。收音机窗口只在收音机页打开时存在，所以窗口不存在时按钮置灰，而不是盲发消息。另外只能控制，读不到歌名和频率。

**Q7. 受限内存下如何做图形绘制？**
整个界面只用两张 800×480×16 bpp 的后备位图（约 1.5 MB），没有图片资源，图标由代码绘制。重绘由 1 Hz 定时器和事件驱动，不跑动画循环，隐藏时不重绘。真正的内存风险来自凯立德：它在后台时系统空闲内存降到约 10 MB，这一点记为已知限制，没有通过裁剪 Smart451-OS 解决。

**Q8. 如何验证 OEM 功能兼容性？**
分三层：编译后用 `pe_check.py` 检查格式和依赖；上车前确保每个功能都有 Probe 或日志能观察的结果；上车后按书面清单逐项执行，拔卡后读 `s451.log`（每次遥控都记录窗口句柄和 `PostMessage` 返回值）。每轮前后比对 `Shell.ini`、`maplaunch.ini` 的哈希，确认没有改动原有文件。

**Q9. 开机自启是怎么实现的？如何保证可恢复？**
没有改注册表或 Shell 配置。实车发现 Shell 会恢复断电前在前台的导航程序，而导航路径已经指向 Smart451-OS，所以熄火时它在前台，下次点火就会自动进入。恢复方面，程序不做崩溃自重启，避免开机死循环；最坏情况在原车设置里把导航路径改回即可，原导航文件没有被修改。

**Q10. 为什么没有继续做原生 CarPlay？**
CarPlay 要求车机完成 MFi 认证，认证依赖硬件协处理器和 Apple 授权，个人自用配件不在计划范围内。车机没有该芯片，加芯片违反零新增硬件的约束，从商用设备提取的身份我选择不使用。即使不考虑认证，WinCE 上也要自写 USB 类驱动、iAP2、IPv6 和 AirPlay 会话，并在没有可用硬解接口的单核 ARM 上实时解码 H.264，没有可行性依据。

**Q11. 如果移植到另一台 WinCE 车机，主要障碍是什么？**
与平台无关的部分（GDI 界面、GPSID、DirectShow、行程统计、构建和校验工具）可以直接复用。需要重新做的是 OEM 相关部分：Shell 的窗口类名和标题、按钮坐标、导航路径的保存方式和自启动行为，这些都要用 Probe 重新采集。此外界面按 800×480 写死，字体依赖车机自带的 SimSun 和 Arial。

## 11. Project Structure｜项目结构

```text
Smart451OS/
├── README.md
├── .gitignore
├── docs/
│   ├── PLATFORM_ANALYSIS.md     # 硬件画像、PE 分析、OEM Shell 分析、自启动研究、CarPlay 评估
│   ├── BUILD_AND_DEPLOY.md      # 工具链、编译、PE 校验、产物哈希、部署与恢复
│   └── TEST_REPORT.md           # 各阶段实车测试记录
├── src/
│   ├── os/                      # Smart451-OS 主程序
│   │   ├── s451.h               # 共享声明、布局常量、自定义消息
│   │   ├── main.c               # 窗口、页面、输入、单实例、与 Shell 切换
│   │   ├── ui.c                 # 主题、字体、GDI 绘制、图标、命中区域
│   │   ├── gps.c                # GPSID 读取线程与有效性判断
│   │   ├── trip.c               # 行程统计（只存 4 个数字）
│   │   ├── media.c              # DirectShow 播放线程与音乐扫描
│   │   ├── sys.c                # 日志、系统采样、测试音
│   │   └── oem.c                # 原车蓝牙 / FM 按钮表与消息投递
│   ├── probe/smart451_probe.c   # Smart451-Probe：13 项只读能力检测
│   ├── diag/smart451_diag.c     # Smart451-Diag：一次性系统清单
│   └── hello/hello.c            # HelloWinCE：最小全屏程序
└── tools/
    ├── build.sh                 # Docker CeGCC 构建 + PE 检查
    ├── pe_check.py              # 按 OEM 画像检查产物
    ├── pe_scan.py               # 纯标准库 PE 解析器
    ├── xref.py                  # ARM / Thumb 字符串与导入交叉引用、反汇编（需 capstone）
    └── inventory.py             # TF 卡文件清单（CSV）
```

## 12. Known Limitations｜已知限制

- 测试只有几次短时间运行：v0.3.2 单次约 7.5 分钟，历史最长约 9 分钟；30 分钟以上连续运行未验证。
- USB 存储读取、wma / wav 播放未验证。
- 行程统计只做过短距离测试，完整行驶场景未验证。
- 蓝牙歌名和 FM 当前频率读不到：原车 Shell 自绘这些内容，不暴露文字。
- 蓝牙和 FM 控制依赖 OEM Shell：收音机页需先在原车打开过且仍存在；蓝牙页需开机后进入过一次。
- 按钮坐标取自皮肤"黑橙"，更换皮肤或 Shell 版本可能导致遥控失效。
- 凯立德在后台运行时系统空闲内存可能降至约 10 MB。
- 布局固定为 800×480，只在一台车机上验证过，跨型号兼容性未验证。
- 设置页的版本行仍显示旧的阶段标签"（Stage 3）"，属于界面文案，为保持 v0.3.2 产物不变未修改。

## 13. Documentation｜项目文档

| 文档 | 内容 |
| --- | --- |
| [docs/PLATFORM_ANALYSIS.md](docs/PLATFORM_ANALYSIS.md) | 硬件与系统画像、OEM 二进制分析、TF 卡写入规则、探测工具、`Manager.exe` 分析、OEM 窗口与按钮坐标、自启动研究、CarPlay 评估 |
| [docs/BUILD_AND_DEPLOY.md](docs/BUILD_AND_DEPLOY.md) | 工具链选择、构建流程、PE 校验规则、v0.3.2 产物哈希、部署、恢复与卸载 |
| [docs/TEST_REPORT.md](docs/TEST_REPORT.md) | Stage 1 到 v0.3.2 的实车测试方法、结果与问题记录 |

## Notes｜说明

- 本仓库只包含本人编写的源码和文档，不包含路畅、凯立德或微软的任何二进制、地图、授权文件或固件。文中出现的厂商名、文件路径、窗口类名和导出名仅用于描述兼容性分析。
- Smart451-Probe 的 OemCopy 和截图功能会在 TF 卡上生成 OEM 文件副本和截图；这些产物以及程序日志可能含受版权保护的文件或个人信息（GPS 位置、手机名称、通讯录），请勿公开。`.gitignore` 已排除相关目录。
- 本项目与 smart、梅赛德斯-奔驰、路畅科技、凯立德均无关联。行驶中请尽量减少操作，使用风险自负。
- 仓库暂未附带开源许可证。
