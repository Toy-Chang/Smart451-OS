# Test Report｜实车测试记录

全部测试在同一台车上完成：Smart Fortwo 451，路畅 `TT4X0BD` 后装车机，Windows CE 6.0 build 3122。测试日期 2026-12-16。

数据来源：实车照片、用户现场观察，以及程序写在 TF 卡上的日志（`diag_*.txt`、`probe_*.log`、`data/s451.log`、`data/trip.txt`）。日志含 GPS 坐标、手机名称等个人数据，未公开；本文只引用统计值和事件记录。

测试方法：每轮测试前在 Mac 上部署，车上按清单逐项执行，拔卡回 Mac 读日志。每轮前后比对 TF 卡根目录的 `Shell.ini`、`maplaunch.ini` 哈希，均未变化。

---

## 1. 阶段与版本

| 阶段 | 内容 | 产物 | 实车结果 |
|---|---|---|---|
| 0 Platform Identification | TF 卡静态分析、PE 分析、CarPlay 评估 | `tools/pe_scan.py`、`tools/inventory.py` | 不涉及 |
| 1 Native App & Toolchain | CeGCC 工具链、最小程序、系统清单 | HelloWinCE、Smart451-Diag v0.1 / v0.2 | 通过 |
| 2 HAL & OEM Research | 硬件能力探测、OEM Shell 分析 | Smart451-Probe v0.1 / v0.2、`tools/xref.py` | 通过 |
| 3 Modern HMI & Apps | 仪表、行程、音乐、应用、设置 | Smart451-OS v0.2.0 / v0.2.1 | 通过（部分项待测） |
| OEM Integration | 蓝牙音乐与 FM 遥控 | Smart451-OS v0.3.0 / v0.3.1 | 通过 |
| Bug Fix | macOS `._*` 文件过滤 | Smart451-OS v0.3.2 | 通过 |

---

## 2. Stage 1：工具链与系统清单

### HelloWinCE

实车照片显示深色全屏窗口：`Smart451-OS Hello WinCE`、`Screen 800x480 CE 6.0 build 3122`、`Tap to exit`。

结论（Confirmed）：CeGCC ARMV4I 产物可被加载；按名称导入的 coredll 函数全部可解析；`WS_POPUP` 全屏窗口可用。

### Smart451-Diag v0.1：被中途结束

| 现象 | 证据 |
|---|---|
| 运行中没有界面 | v0.1 只在结束时弹 MessageBox |
| 共生成 24 份报告，无一份完整 | 每份都在不同位置截断，没有一份到达 `PROCESSES` 段 |
| 短时间内反复启动，单次运行越来越短 | 约 14 s 内启动 11 次；24 份报告大小从约 23 KB 到 431 B 不等，越往后越短 |

推断（Inferred）：进程被外部结束，而不是自身崩溃（截断点每次不同，且发生在只读循环中）。最可能的原因是 OEM Shell 在导航进程启动后一段时间内找不到窗口，就结束并重启它。

### Smart451-Diag v0.2：完整运行

修改：启动即创建全屏窗口并显示进度，每段之间处理消息队列。

结果：9 段全部到达 `END`，总耗时 39.2 s（注册表 30.7 s，`\Windows` 列表 7.2 s）。有窗口后不再被结束，支持上面的推断（未做对照实验）。

这一结论成为 Smart451-OS 的启动规则：**先创建窗口，再初始化其他模块**（`main.c`）。

---

## 3. Stage 2：Smart451-Probe

### Probe v0.1（`Run All` 3 次）

| 项 | 结果 | 状态 |
|---|---|---|
| System | 空闲内存 43–47 MB；空闲时 CPU 占用约 3%（`GetIdleTime` 1 s 采样）；2000 万次整数循环 337–348 ms | Confirmed |
| 模块列表 | toolhelp `Module32First` 未返回模块 | Unknown |
| Shell | 19 个顶层窗口；`Manager.exe` 拥有 `Roadrover Manager` 与多个 `CISWnd` 窗口，均 800×480 | Confirmed |
| GPS | `GPSGetPosition` 6 次中 5 次有效（首次为冷数据）；2D / 3D 定位，7 颗卫星参与定位、12 颗可见，HDOP 1.1；`COM1:` 4 s 内读到 16 句 NMEA（`GPGGA`、`GPRMC`、`GPVTG`、`GPGSA`，1 Hz） | Confirmed |
| Display | 全屏 `FillRect` 基准 652–741 次/秒；全屏 `BitBlt` 基准 448–451 次/秒；`DrawText` 300 次 51–55 ms | Confirmed |
| Audio | 0.5 s 提示音实际播放（`WHDR_DONE`）；用户听到提示音，同时蓝牙音乐音量变小 | Confirmed |
| BT / FM | 微软蓝牙栈文件 0/6；`RDO1:` 可以 access=0 打开 | Confirmed |
| USB | 无新卷（未插 U 盘） | 未测 |
| OemCopy | 复制 104 个文件；16 个 ROM（XIP）模块返回 err=5 | Confirmed |
| Touch | 5 点命中 5/5（首轮因未及时点击超时）；拖动时 move 事件 6–21 Hz | Confirmed |
| Switch | 隐藏 10 s 期间前台为 `Roadrover Manager`，Probe 未被结束，`SetForegroundWindow` 回到前台成功 | Confirmed |
| 自启动 B1 | 熄火 30 s 后点火：回到原车主界面，未进入 Probe | 本次不成立 |

Display 一行是 GDI 调用吞吐量的基准，**不是**屏幕实际刷新帧率。它的用途是说明 800×480 整屏双缓冲重绘的开销远小于 1 Hz 刷新所需的预算。

### Probe v0.2：OEM 页面采集

`Capture OEM page` 共 3 次，均成功。得到收音机页、蓝牙页的窗口结构和按钮坐标，见 [PLATFORM_ANALYSIS.md §7](PLATFORM_ANALYSIS.md#7-oem-页面窗口与按钮坐标)。

---

## 4. Stage 3：Smart451-OS v0.2.0 / v0.2.1

| # | 项 | 结果 | 状态 |
|---|---|---|---|
| 1 | 启动 | 从进程启动到 UI 可用 320–526 ms（日志 `ui ready in`） | Confirmed |
| 2 | 仪表 | 实车照片：`17 km/h`、`东北 23°`、`GPS 3D · 8星`，海拔有效 | Confirmed |
| 3 | GPS 定位率 | 3 次运行分别为 348/350、56/59、232/235 次采样有效 | Confirmed |
| 4 | 行程 | 照片与 `trip.txt` 一致：里程 0.4 km（407 m）、平均 14.8 km/h、最高 27.6 km/h、行驶 1:39、总时长 6:35 | Confirmed（短距离） |
| 5 | 页面切换 / 触摸 | 用户反馈无问题 | Confirmed（主观） |
| 6 | 本地音乐 | `music\` 目录不存在，扫描为 0；DirectShow 初始化成功 | 未测播放 |
| 7 | 返回原车 / 再进入 | 10 余次 `hide to oem` → `show (re-entry)`，均成功 | Confirmed |
| 8 | 原车蓝牙页 | 首次窗口不存在；在原车进一次蓝牙后可打开 | Confirmed（有前提） |
| 9 | 启动凯立德 | `CreateProcess` 成功，返回 Smart451-OS 正常 | Confirmed |
| 10 | USB | — | 未测 |
| 11 | 设置页 | 正常 | Confirmed |
| 12 | 稳定性 | 单次最长约 7 分钟，无崩溃 | 部分 |
| 13 | 退出 | 正常回到原车界面 | Confirmed |
| — | **开机自启** | 熄火时 Smart451-OS 在前台，再点火后约 7.4 s（日志 `t=7447`、`t=7490`）自动启动；未修改任何内部配置 | Confirmed |

内存风险（Confirmed）：凯立德在后台运行时，空闲内存降到约 10 MB（负载约 90%），CPU 约 20%；关闭凯立德后回到约 66 MB。

v0.2.1：原车蓝牙窗口不存在时，提示并切回原车主界面；去掉已验证项的"待测试"字样。逻辑改动小，未单独实车测试。

---

## 5. v0.3.0 / v0.3.1：蓝牙音乐与 FM 遥控

v0.3.0 实现了两种按法，实车对比后保留一种：

| 方式 | 做法 | 实车结果 | 结论 |
|---|---|---|---|
| 消息方式 | `PostMessage(WM_LBUTTONDOWN / WM_LBUTTONUP)` 投递到 OEM 窗口 | 蓝牙上一首 / 播放暂停 / 下一首由手机实际执行；FM 频率 ±、搜台、预设 1–8、FM1 / AM 切换由原车实际执行；屏幕始终停在 Smart451-OS | **采用** |
| 模拟触摸 | OEM 窗口置前 → `mouse_event` → 约 0.4 s 后切回 | 能执行，但屏幕会跳到原车页面；日志记录 `err=6` | 用户判定不可接受，**弃用** |

日志中共 57 条 `oem` 记录。

v0.3.1：删除模拟触摸方式及设置页中的切换按钮，遥控固定为消息方式。

v0.3.1 实车：

| 项 | 结果 | 状态 |
|---|---|---|
| 开机自启 | 点火后不按 NAVI，约 7.5 s 进入（`t=7520`） | Confirmed（重复验证） |
| 本地音乐 | 1 首 mp3：`RenderFile hr=0`，用户确认有声音 | Confirmed |
| 本地音乐 → 蓝牙 / FM | 切换音源后遥控正常 | Confirmed |
| 内存 | 播放本地音乐时空闲约 54–56 MB | Confirmed |
| **Bug** | macOS 复制时生成的 `._<歌名>.mp3` 被当成歌曲，播放失败 `hr=0x8004022f` | Confirmed |

---

## 6. v0.3.2：AppleDouble 文件过滤

修改：扫描音乐时跳过以 `._` 开头的文件（`media.c` `is_audio`）。

实车（日志时间 16:01–16:08）：

| 项 | 结果 |
|---|---|
| 开机自启 | 约 7.5 s |
| 音乐扫描 | `media scan count=1`，`._` 文件已跳过 |
| 本地播放 | `RenderFile hr=0` |
| 蓝牙播放暂停 / 下一首 | 正常 |
| FM 预设 | 正常 |
| 连续运行 | 约 7.5 分钟，无崩溃 |
| 空闲内存 | 42–57 MB |
| CPU 占用 | 3%–25%（状态栏显示值，`GetIdleTime` 计算） |

---

## 7. 汇总

| 测试项 | 结果 |
|---|---|
| 开机自动启动 | 点火后约 7.5 s 进入（v0.2.0、v0.3.1、v0.3.2 均观察到） |
| 自研全屏 HMI、触摸 | 正常 |
| GPS 车速 / 方向 / 海拔 | 正常 |
| 行程统计 | 短距离测试正常；完整行程未验证 |
| 本地音乐 | 正常（mp3，1 首） |
| 蓝牙播放 / 暂停 / 下一首 | 正常 |
| FM 预设、搜台、频率 | 正常 |
| macOS AppleDouble 文件过滤 | 正常 |
| 返回原车 / 再进入 | 正常 |
| 启动凯立德 | 正常 |
| CPU 占用 | 3%–25% |
| 空闲内存 | 42–57 MB（凯立德在后台时约 10 MB） |
| v0.3.2 单次运行 | 约 7.5 分钟无崩溃 |
| 历史最长单次运行 | 约 9 分钟 |
| wma / wav 播放 | 未验证 |
| USB 设备读取 | 未验证 |
| 30 分钟以上连续运行 | 未验证 |
| 其他车机型号、其他 OEM 皮肤 | 未验证 |

以上为几次短时间实车测试的结果，不代表长期稳定性。
