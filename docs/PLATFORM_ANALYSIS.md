# Platform Analysis｜平台识别、二进制分析与 OEM 集成研究

本文记录 Smart451-OS 开发前及开发中对目标车机的分析：硬件与系统画像、OEM 二进制结构、OEM Shell 内部机制、自启动路径和原生 CarPlay 可行性。README 中的设计决策以本文为依据。

证据来源：

- 车机原始 TF 卡在 Mac 上的只读静态分析（Stage 0）。
- 自研只读工具 `Smart451-Diag`、`Smart451-Probe` 在实车上的运行记录（Stage 1–2）。
- 由 Probe 从车机复制到 TF 卡的 OEM 文件，在 Mac 上用 [`tools/pe_scan.py`](../tools/pe_scan.py)、[`tools/xref.py`](../tools/xref.py) 做静态分析。

原始日志、截图和 OEM 副本含路畅 / 凯立德版权内容或个人数据，**未包含在本仓库中**。本文只保留分析结论和必要的标识符（窗口类名、文件路径、导出名等）。

状态标记：

| 标记 | 含义 |
|---|---|
| **Confirmed** | 有直接证据（实车运行结果、文件、注册表、字符串或反汇编） |
| **Inferred** | 根据证据推断，未直接验证 |
| **Unknown** | 信息不足 |
| **Blocked** | 存在明确障碍，当前约束下不可行 |

---

## 1. 结论摘要

| # | 结论 | 状态 |
|---|---|---|
| 1 | 车机为深圳路畅科技 PRIMA 平台，平台名 `TT4X0BD`，运行 Windows CE 6.0 build 3122 | Confirmed（注册表 `HKLM\Ident`、`HKLM\Platform`、`GetVersionEx`） |
| 2 | 应用 ABI 为 ARMV4I（ARM + Thumb-1 interworking）；CeGCC `-march=armv4t` 产物可直接运行 | Confirmed |
| 3 | SoC 属 SiRF / CSR atlas / Prima 系，ARM11 世代 | Inferred（BSP 驱动命名、版本串、公开资料） |
| 4 | OEM Shell 为 `\StaticStore\I9\Manager.exe` 2.86.5，内置蓝牙协议栈并控制收音机驱动 | Confirmed |
| 5 | 蓝牙、FM 不能由第三方程序直接调用，只能经 OEM Shell 的界面执行 | Confirmed（直接调用 Blocked；界面方式已实车验证） |
| 6 | GPS 可通过系统 GPS Intermediate Driver（`gpsapi.dll`）只读访问，不与导航争用原始串口 | Confirmed |
| 7 | OEM Shell 会恢复断电前在前台的"导航程序"，导航路径指向自研程序即可实现开机自启 | Confirmed（实车重复验证），机制细节 Inferred |
| 8 | 零新增硬件条件下的原生有线 CarPlay 不可行 | **Blocked**（Apple MFi 认证需要硬件认证协处理器） |

---

## 2. 硬件与系统画像

最终画像（合并 Stage 0 静态推断与 Stage 1–2 实车结果）：

| 项 | 值 | 状态 | 依据 |
|---|---|---|---|
| 品牌 / 方案 | `HKLM\Ident`：`Desc = Shenzhen Roadrover Technology`，`Name = Prima`，`Version = CN-PRIMA-128-V1.59` | Confirmed | Diag v0.2 |
| 平台名 | `HKLM\Platform`：`Name = TT4X0BD` | Confirmed | Diag v0.2 |
| OS | Windows CE 6.0 build 3122 | Confirmed | `GetVersionEx`，HelloWinCE 屏幕显示 |
| CPU 原始值 | `ProcessorArchitecture=5`（ARM）、`dwProcessorType=2577`、`Level=4`、`Revision=0x0002`、单核、页大小 4096 | Confirmed（原始值） | `GetSystemInfo` |
| CPU 核型 | ARM11 世代（公开资料中 SiRFprima 为 ARM11 核） | Inferred | 见下方说明 |
| 物理内存 | `TotalPhys` 97,267,712 B（约 92.8 MiB 可供 OS 使用）；版本串含 `128`，推测板载 128 MB | Confirmed / Inferred | `GlobalMemoryStatus` |
| 空闲内存 | 无导航运行时约 43–57 MB；凯立德在后台时约 10 MB | Confirmed | Diag、Probe、Smart451-OS 日志 |
| 显示 | 800×480，16 bpp，电阻触摸屏 | Confirmed | `GetSystemMetrics`、`GetDeviceCaps` |
| 音频 | `waveOut` 2 个设备（`SA-1110 Stereo`、`Audio Output`）；驱动 `wavedev.dll`、`wav_proxy.dll`、`wav_wm8758.dll`（Wolfson WM8758 codec）、`wav_usbaudio.dll` | Confirmed | Diag、Probe |
| GPS | `COM8:` = `Drivers\BuiltIn\GPS`（`gps.dll`、`SPGOD_CE_DLL.dll`）；`COM1:` = GPS Intermediate Driver 多路复用口；`GPD0:`；`gpsapi.dll` 可用 | Confirmed | Diag 注册表 |
| 蓝牙 | CSR BlueCore05 模块，经 UART + BCSP 由 `Manager.exe` 内置的 Anwsoft 协议栈管理；系统中没有微软蓝牙栈 | Confirmed（字符串、文件缺失）；所用 COM 口 Inferred | `Manager.exe` 静态分析 |
| 收音机 | `RDO1:` = `Drivers\BuiltIn\Radio`（`radio.dll`） | Confirmed（驱动存在）；IOCTL 协议 Unknown | Diag |
| USB | `OTG1:` = `usbotg1.dll`；Host 客户端驱动 `usbmsc.dll` + `usbdisk6.dll`、`usbhid.dll` 等已配置；当前为设备模式（RNDIS） | Confirmed（驱动配置）；U 盘实际识别 Unknown | Diag |
| 图形 / 视频 | PowerVR：`ddi_powervr.dll`、`libGLES_CM.dll`（OpenGL ES 1.x）、`libEGL.dll`、`pvr_mved1.dll`；DirectShow `quartz.dll`；`\StaticStore\I9\Filters\` 下 VisualOn 解码器 | Confirmed（文件）；H.264 能力 Unknown | Diag、Probe |
| 存储根 | `\NAND FLASH`、`\StaticStore`、`\Storage Card`（TF 卡）、`\Windows`、`\Temp` 等 | Confirmed | Diag |
| 网络栈 | `tcpstk.dll`、`tcpip6.dll`、`ws2.dll`、`ndis.dll` | Confirmed | Diag |
| 字体 | `\Windows\simsun.ttc`、`\Windows\arialbd.ttf` | Confirmed | Diag 文件列表 |

**关于 CPU 型号：** CE 的 `winnt.h` 中 2577 对应常量 `PROCESSOR_STRONGARM`。CE 在 ARM 平台上常返回这一通用值，`waveOut` 设备名 `SA-1110 Stereo` 也更像沿用了微软参考 BSP 的命名，二者都不能用来确定实际核型。实际核型、主频没有直接证据，本项目只把它当作"支持 ARMv4T 指令的 ARM 处理器"对待，编译目标保持 ARMV4I。

**SoC 推断依据：** 版本串 `CN-PRIMA-128`；BSP 驱动名 `atlasserial.dll`、`atserisr.dll`；公开资料中 SiRFprima 为 ARM11 + DSP + Imagination 3D 核的车载导航平台。证据只指向"atlas / Prima 系"，具体芯片型号保持 Unknown。

---

## 3. OEM 二进制分析

工具：[`tools/pe_scan.py`](../tools/pe_scan.py)（纯 Python 标准库，解析 PE Header、Section、导入、导出、资源和字符串）。

### 3.1 TF 卡上的 OEM 程序

| 文件 | Machine | 类型 | Linker | Subsys Ver | 导入 | 导出 |
|---|---|---|---|---|---|---|
| `adjust.exe` | THUMB | EXE | 6.24 | 5.0 | COREDLL ×5 | — |
| `NaviOne.exe` | ARM | EXE | 6.24 | 4.0 | COREDLL ×36 | — |
| `NaviOne.dll` | THUMB | DLL | 6.24 | 5.0 | COREDLL ×231、`Phrase2`、`WS2.dll`、`MMTimer.dll` | `CNV_DLL_MAIN` |
| `NaviOneSCH.dll` | THUMB | DLL | 6.24 | 5.0 | COREDLL ×108、`WS2.dll` ×7 | `cnv_plugin_*` |
| `Phrase2.dll` | ARM | DLL | 6.24 | 4.20 | COREDLL ×2 | `PPHWRFindPhrase` |
| `NaviAdaptor.dll` | THUMB | DLL | 6.24 | 5.0 | COREDLL ×28 | `cnv_hmi_GetAdaptInfo` |

共同特征（Confirmed）：

- 全部为 PE32，Subsystem = `WINDOWS_CE_GUI (9)`，没有签名目录。车机加载器不校验签名，任意 ARMV4I GUI 程序都可被启动。
- Machine 为 `0x1c0 ARM` 或 `0x1c2 THUMB`；调试信息中的构建配置名为 `ARMV4IDbg`，导出名含 `_ARMV4I`。应用 ABI 是 ARMV4I。
- 系统依赖以 `coredll.dll` 为主（导航 DLL 另导入 `ws2.dll`、`mmtimer.dll`），且 OEM 程序全部**按序号**导入。CE coredll 同时按名称导出，所以自研程序按名称导入也能解析（实车已确认）。
- Linker 6.24 属 eMbedded Visual C++ 4 / CE 5 SDK 世代（Inferred）。`SubsystemVersion` 4.0–5.0 只代表 SDK 目标下限，不代表车机运行的 CE 版本。

### 3.2 凯立德导航包结构

| 发现 | 状态 |
|---|---|
| 6 个导航目录（`NaviOne`、`MXNavi`、`RtNavi` 等）中的 exe / dll 的 SHA-256 完全相同，是同一套程序的改名副本 | Confirmed |
| `NaviOne.exe` 是加载器：按自身文件名拼出同名 DLL 并调用其入口，所以改名后的副本仍能找到各自的 DLL | Confirmed（字符串） |
| 用途：一份程序匹配不同车机 Shell 的默认导航路径 | Inferred |
| `NaviOne.dll` 读取存储卡 CID 和 NAND 序列号，地图授权很可能绑定存储介质 | Inferred |

最后一条是实际风险：把 TF 卡镜像恢复到另一张卡，导航可能提示无授权。所以全程在原卡上增量修改，不复制地图数据。

### 3.3 `adjust.exe`

4 KB Thumb 程序，只导入 5 个 COREDLL 函数，含字符串 `TouchCalibrate`：动态取 `coredll!TouchCalibrate` 并调用系统触摸校准（Confirmed）。

---

## 4. TF 卡、启动配置与写入规则

| 文件 / 位置 | 内容 | 结论 |
|---|---|---|
| TF 卡 | FAT32，8 GB，约 92% 已用（地图数据约 7.26 GB） | 单文件 < 4 GiB；macOS 写入会生成 `._*` AppleDouble 文件 |
| `Shell.ini`（卡根） | `\sdmmc\Navione\Navione.exe` | 通用导航包自带；本机根目录只有 `\Storage Card`，没有 `\sdmmc`，Inferred 本机 Shell 不读它 |
| `maplaunch.ini`（卡根，GBK） | 导航与触摸校准两个入口 | 车机是否读取 Unknown；本项目未修改 |
| `\StaticStore\I9\Navigator.ini`（车机内部） | 单行 ASCII，导航程序完整路径 | Confirmed：车机"导航路径设置"写入此文件，由 Shell 自己维护 |
| `NaviOne\NaviParamsFile\*.cld` | 导航运行时写入的状态，含行驶记录 | 含个人数据，不得公开 |

**卡根目录触发文件（Confirmed，`Manager.exe` 字符串）：** Shell 引用 `\Storage Card\Update.exe`、`\USB Disk\Update.exe`（"Update system"）、`\Storage Card\Logo.bmp`、`\Storage Card\Navigate7.exe`、`\Storage Card\TestTxt.txt`。同厂 PRIMA 平台的公开资料也提到 SD 卡根目录的固件和 Logo 文件会在开机时被刷写。

由此得出本项目的硬性规则：**TF 卡和 U 盘根目录不放任何新文件**，所有项目文件只放在 `Smart451-OS\` 目录内。

---

## 5. 探测工具设计

为了在不修改车机的前提下拿到证据，先后开发了三个只读工具。源码见 [`src/hello/`](../src/hello/)、[`src/diag/`](../src/diag/)、[`src/probe/`](../src/probe/)。

| 工具 | 目的 | 写入 |
|---|---|---|
| HelloWinCE | 验证工具链产物能在车机加载：全屏窗口显示分辨率与 CE 版本 | 无 |
| Smart451-Diag v0.2 | 一次性系统清单：OS / CPU / 内存 / 屏幕、音频设备、进程、顶层窗口、存储根、`\NAND FLASH`、注册表（只读）、coredll 导出表 | 仅 exe 同目录 `diag_<tick>.txt` |
| Smart451-Probe v0.2 | 13 项可单独运行的能力检测，带进度界面 | `probe_<tick>.log`、`analysis\oem\`、`analysis\capture\` |

Probe 的约束（写在源码头部，Confirmed 已遵守）：

- 不发送 IOCTL，不写串口，不调用 `SetCommState`，不写注册表。
- 不打开 `COM8:`（导航使用的原始 GPS 口），GPS 只经 GPSID 与其多路复用口 `COM1:` 读取。
- 每项在独立线程运行，UI 线程用 `WaitForSingleObject` 等待超时；超时项标 `TIMEOUT` 后继续下一项，界面不阻塞，`Exit` 随时可用。
- 日志先写内存缓冲，每项结束才写卡（Diag v0.2 每行 `fflush`，注册表段耗时 30.7 s，是这一改动的原因）。

| # | 检测项 | 内容 |
|---|---|---|
| 1 | System | OS / CPU / 内存；`GetIdleTime` 测 CPU 占用；整数循环耗时；进程与模块 |
| 2 | Shell | 前台窗口、全部顶层窗口及 3 层子窗口（类名、标题、样式、位置） |
| 3 | Files | 遍历 `\StaticStore`、`\NAND FLASH` 等目录 |
| 4 | Registry | `HKLM\init`、驱动、GPS、显示、触摸、音频等键 |
| 5 | GPS | `GPSGetPosition` 6 次；只读打开 `COM1:` 读 4 s NMEA |
| 6 | Display | 全屏 `FillRect` / `BitBlt` / `DrawText` 计时 |
| 7 | Audio | `waveOut` 设备能力；播放 0.5 s 低音量提示音 |
| 8 | BTFM | 微软蓝牙栈文件是否存在；`RDO1:` 以 access=0 打开（不发命令） |
| 9 | USB | 根目录新卷 |
| 10 | OemCopy | 复制 OEM 文件到 TF 卡供 Mac 离线分析 |
| 11 | Touch | 5 点命中测试与拖动事件频率 |
| 12 | Switch | 隐藏自己 10 s、置前 OEM Shell，观察是否被结束、能否回到前台 |
| 13 | Capture OEM page | 隐藏 12 s，记录窗口树并截两张整屏 BMP |

---

## 6. OEM Shell（`Manager.exe`）分析

对象：Probe OemCopy 复制回来的 `\StaticStore\I9\Manager.exe`。工具：`pe_scan.py` + `xref.py`（capstone，装在临时 venv，用后删除）。分析只用于确认可用的集成方式，本文只记录结论。

### 6.1 基本信息

| 项 | 内容 | 状态 |
|---|---|---|
| 位置与版本 | `\StaticStore\I9\Manager.exe`；版本 2.86.5（同目录 `SIZE.TXT` 版本表） | Confirmed |
| 代码模式 | PE Machine 字段为 THUMB，但函数序言统计显示主体是 ARM 模式代码（`xref.py` 据此自动选择反汇编模式） | Confirmed（指令统计） |
| 进程 / 窗口 | 进程 `Manager.exe`；主窗口类 `Roadrover Manager`（标题 `MAGR`）；各功能页为 `CISWnd` 类的顶层窗口，均为 800×480 | Confirmed（Diag、Probe） |
| 启动链 | `HKLM\init`：`device.dll`(20) → `gwes.dll`(30) → `connmgr.exe`(46) → `start.exe`(50) → `servicesStart.exe`(60) → `Gpsmc.exe`(100)；`Manager.exe` 不在 init 中 | Confirmed |
| `start.exe` → `Manager.exe` | `start.exe` 由 init 启动，运行后不在进程表中 | Inferred：它拉起 `Manager.exe` 后退出 |

### 6.2 蓝牙

- `Manager.exe` 内含 Anwsoft 蓝牙协议栈（A2DP、AVRCP、电话簿、拨号），经 CSR BlueCore 串口协议 BCSP 连接 BlueCore05 模块（Confirmed，字符串）。
- `\Windows` 中没有微软蓝牙栈文件（Probe 检测 0/6），CE 标准蓝牙 API 不可用（Confirmed）。
- 串口由 Shell 打开并独占，第三方程序无法共享该 UART（Inferred，基于串口独占语义）。

结论：直接控制蓝牙 **Blocked**。

### 6.3 收音机

- Shell 以读写方式打开 `RDO1:`，同一驱动封装对象还打开 `I2C1:`、`I2C2:`（Confirmed，反汇编）。
- 全程序的 `DeviceIoControl` 调用都集中在这一个驱动封装类中（Confirmed）。IOCTL 的参数格式 Unknown，本项目没有继续还原。
- `radio.dll` 是 ROM（XIP）模块，`CopyFile` 返回 err=5，无法复制做静态分析（Confirmed）。

结论：直接驱动 FM 需要还原私有 IOCTL 协议并与 Shell 争用设备，I2C 写错有让收音芯片进入异常状态的风险。未采用。

### 6.4 控制路线比较

| 路线 | 做法 | 主要问题 | 结论 |
|---|---|---|---|
| A 直接驱动 FM | 自己打开 `RDO1:` / `I2C1:` 发 IOCTL | 协议未知；与 Shell 争用设备；有硬件状态风险 | 不采用 |
| B 直接控制蓝牙 | 自己实现 BCSP / AVRCP | UART 被 Shell 占用 | **Blocked** |
| C 操作 OEM 界面 | 向 Shell 自己的 FM / 蓝牙窗口投递点击消息，动作由 Shell 执行 | 依赖窗口标题与按钮坐标；读不到频率与歌名 | **采用**，v0.3.0 起实车验证通过 |
| D 注入面板按键 | 复用 `KEY1:` / `Roadrover_Key_Event` 路径 | 需要继续反汇编按键路径 | Unknown，未继续 |

### 6.5 其他发现

| 项 | 内容 | 状态 |
|---|---|---|
| 导航混音 | Shell 用命名事件和窗口消息与导航程序协调语音混音 | Confirmed（名称）；Smart451-OS 未使用 |
| 本地播放压低蓝牙音乐 | Probe 播放提示音时，用户听到蓝牙音乐音量变小 | Confirmed（现象）；机制 Inferred |
| `AudioInterface.dll` | 凯立德插件引用的 `NAND\Program\AudioInterface.dll` 在本机不存在 | Confirmed |
| 外部程序配置 | `CONFIG.INI` 有 `agent_path` 键，指向的程序在本机不存在 | Confirmed（键存在）；启动时机 Unknown |
| 开机 Logo | Shell 自带"图片设为开机 Logo"功能，写入位置推测为内部 Flash | Inferred；未尝试 |

---

## 7. OEM 页面窗口与按钮坐标

来源：Probe v0.2 `Capture OEM page`（3 次，均成功）的窗口树与 6 张 800×480 截图。截图含手机名称，未公开。

| 页面 | 窗口 | 子窗口 | 生命周期 |
|---|---|---|---|
| 收音机 | `CISWnd`，标题 `RADIO `（**末尾有一个空格**），0,0,800,480 | 无，按钮全部由 Shell 自绘 | 只在收音机页打开时存在；切到其他页后窗口销毁 |
| 蓝牙 | `CISWnd`，标题 `CIS Bluetooth` | `Keypad`、`Contacts`、`History`、`Set`、两个 `Edit` | 开机后首次打开蓝牙页时创建，之后一直存在 |

按钮中心坐标（屏幕坐标，取自截图，适用于皮肤"黑橙"）：

| 页面 | 按钮 | x, y |
|---|---|---|
| 蓝牙 | 上一首 / 播放暂停 / 下一首 | 66,361 / 168,361 / 269,361 |
| 收音机 | 频率 − / 频率 + | 55,105 / 735,105 |
| 收音机 | 向下搜 / 向上搜 / 自动搜台 | 398,378 / 553,378 / 708,378 |
| 收音机 | 预设 1–4 / 5–8 | y=225 / y=295，x=111, 306, 500, 690 |
| 收音机 | FM1 / FM2 / FM3 / FM4 / AM | y=448，x=80, 240, 400, 560, 720 |

这张表直接对应 [`src/os/oem.c`](../src/os/oem.c) 中的 `BTN[]`。原车蓝牙页本身只显示手机名称，**不显示歌名**；收音机页的频率由 Shell 自绘，没有子窗口文本可读。

---

## 8. 开机自启动研究

| 候选 | 方法 | 需改内部 | 结果 |
|---|---|---|---|
| B1 Shell 恢复导航 | 熄火时导航程序在前台，Shell 开机后按 `Navigator.ini` 重新启动它 | 否 | Probe 阶段未成立；Smart451-OS v0.2.0 起**成立**，v0.3.1 / v0.3.2 重复验证，点火后约 7.5 s 进入 |
| B2 Shell 设置项 | `CONFIG.INI` 的 `acc_not_save_navi`（未设置） | 是 | 键名 Confirmed，语义 Unknown；未修改 |
| B3 `\Windows\Startup` | CE 标准启动目录 | — | **Blocked**：目录不存在 |
| B4 `HKLM\init` 新增 `LaunchNN` | 在 `start.exe` 后启动 | 是（注册表持久化） | 未尝试 |
| B5 卡根目录触发文件 | 借 Shell / bootloader 的刷写机制 | 可能刷写 Flash | 不采用 |
| B6 `CONFIG.INI agent_path` | 让 Shell 启动外部程序 | 是 | 未尝试 |

B1 两次结果不同的原因 Inferred：Probe 测试时熄火前 Probe 不在前台或已退出；`acc_not_save_navi` 默认未设置，与"Shell 默认保存导航前台状态"一致。最终方案只用 B1，不改任何内部配置。

---

## 9. 原生 CarPlay 可行性评估

项目最初目标是零新增硬件的原生有线 CarPlay。必需链路：

```text
USB Host → iPhone 切换到 CarPlay USB 配置 → iAP2 over USB（含 MFi 认证挑战）→ CDC-NCM 网卡
→ IPv6 link-local + TCP/UDP → CarPlay / AirPlay 会话 → H.264 实时解码（800×480）→ 音频流 → 触摸回传
```

| 环节 | 判断 | 状态 |
|---|---|---|
| MFi 认证 | 认证依赖硬件协处理器和 Apple 授权；个人自用配件不在 MFi 计划范围内。车机没有该芯片，加芯片违反零新增硬件约束，从第三方固件提取的身份按约束不使用 | **Blocked** |
| 软件栈 | 已知开源实现都在 Linux / Android / macOS 上；WinCE 上需自写 usbmux、iAP2、NCM 类驱动（内核态，需 BSP 环境）、AirPlay 会话 | Inferred 工作量极大 |
| 算力 | 没有可调用的 H.264 硬解 SDK，单核 ARM + 约 93 MiB 内存下软解实时视频没有可行性依据 | Inferred 吃紧 |
| USB Host | 驱动已配置，实插未验证 | Unknown |

评估过的开源项目：

| 项目 | 平台 | 认证方式 | 是否适用 |
|---|---|---|---|
| [f-io/LIVI](https://github.com/f-io/LIVI) | Linux / macOS / Android | 需 MFi 芯片或专用硬件 | 否 |
| [andreknieriem/open-headunit](https://github.com/andreknieriem/open-headunit) | Android | 需用户自备证书与私钥 | 否 |
| [zccrs/diplay](https://github.com/zccrs/diplay) | Android | 内置从商用 Dongle 固件提取的身份 | 否（平台不符，认证来源不合规） |
| [rhysmorgan134/node-CarPlay](https://github.com/rhysmorgan134/node-CarPlay) | Node / Electron | 依赖 Carlinkit Dongle | 否（违反无 Dongle 约束） |

结论：在当前约束下，原生 CarPlay 不是改代码能解决的问题。项目随后转为在原有 WinCE、BSP、驱动和 OEM Shell 之上的应用层现代化。

---

## 10. 参考资料

- SiRFprima 平台：[EE Times](https://www.eetimes.com/sirf-targets-gphone-with-new-multifunction-platform/)、[Embedded Computing Design](https://embeddedcomputing.com/application/consumer/navigation-innovation)
- SiRFatlasV 硬件设计指南目录：[ManualsLib](https://www.manualslib.com/manual/1560521/Sirf-Sirfatlasv.html)
- Windows CE 6.0 OS Design 培训教材：[Microsoft](https://download.microsoft.com/download/8/a/6/8a66a2e1-f2e1-4113-8877-514d6f668fe3/Chapter%201%20-%20Customizing%20the%20Operating%20System%20Design.pdf)
- WinCE 车机运行第三方程序先例：[Ford-WINCE-Autokit](https://github.com/typlo-gh/Ford-WINCE-Autokit)
- 同厂 PRIMA 平台用户资料（固件、Logo 刷写行为）：[ClubLexus 论坛](https://www.clublexus.com/forums/is-2nd-gen-2006-2013/748483-roadrover-cl8018-8-navigation-important-info.html)
- Apple MFi 计划范围：[mfi.apple.com](https://mfi.apple.com/en/who-should-join.html)
- CE6 coredll 导出名表（用于核对导入名）：[gweslab/cerf](https://github.com/gweslab/cerf)
- CeGCC 源码：[davidwed/cegcc](https://github.com/davidwed/cegcc)

检索局限：搜索工具对中文车机论坛覆盖较差，`CN-PRIMA-128` 等版本串没有检索到公开资料，不代表网上没有。
