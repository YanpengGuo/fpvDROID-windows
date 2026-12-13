# fpvDROID for Windows

把一支几十块钱的 **RTL8812BU** USB 无线网卡当成 SDR 用，在 Windows 上收 **5.8 GHz FPV 图传**：模拟（NTSC/PAL，彩色）和 **HDZero**（960×720 / 720p60 / 1080p30 / 窄带），带频谱仪、频道扫描和 OSD 叠加。

这是 [Auburn/fpvDROID](https://github.com/Auburn/fpvDROID)（Android）的 **Windows 原生移植**：解码链（DSP + HDZero）、射频链（wifi-sdr + devourer + libusb）沿用上游，界面重写成 Win32 自绘窗口。**单个 exe，无运行库依赖，不装驱动框架、不需要 Python/Java。**

![画面页](fpvdroid-win/dist/screenshots/1-picture.png)

全屏（`F11` / 双击画面 / 顶栏「全屏」）：

![全屏](fpvdroid-win/dist/screenshots/4-fullscreen.png)

| 频谱 | 日志 |
| --- | --- |
| ![频谱页](fpvdroid-win/dist/screenshots/2-spectrum.png) | ![日志页](fpvdroid-win/dist/screenshots/3-log.png) |

***

## 1. 硬件要求

| 项目 | 要求 |
| --- | --- |
| 网卡 | Realtek **RTL8812BU**（USB ID `0bda:b812`；TP-Link Archer T4U v3 / T3U 亦可） |
| 接口 | **USB 3.0 口 + USB3 线**。网卡冷插时以 USB2 枚举，程序打开适配器时会自动把它切到 USB3（`PAD_CTRL2` 的 `USB23_SW_MODE`），切完设备会重新枚举一次；口或线不支持 SuperSpeed 时切不过去，退回 5 MS/s（模拟勉强能看，HDZero 掉帧） |
| 天线 | 5.8 GHz 天线接在网卡的 **A 口**（第二根接 B 口可开双天线合并 / 择优） |
| 系统 | Windows 10 1809 / Windows 11，x64 |

> 只支持 8812BU/8822B 这一支。8812AU、8821CU、RTL-SDR 棒都不行。
> 8812CU/8812EU（8822C）的代码路径也编进了 exe，但未在真机验证。

## 2. 安装（两步）

1. 把 `fpvDROID-win64.zip` 解压到一个固定目录，例如 `D:\fpvDROID\`（`assets\`、`tools\` 必须跟 exe 同级）。
2. 双击 `fpvDROID.exe`，点右上角 **「打开适配器」**。

**驱动不用你装，也不需要 Zadig。** 压缩包里自带一份 WinUSB 驱动（`tools\winusb\`，驱动日期写成 **2099 年**）。第一次点「打开适配器」时程序会：

1. 把这份驱动装进系统驱动库并绑到 `0bda:b812` 上（这一步弹**一次 UAC**，点「是」）；
2. 打开适配器，状态行变成 `已连接 · RTL8812BU · USB3`。

装好之后**不会再被 Realtek 的网卡驱动抢走**：Windows 给设备选驱动时比驱动日期，我们这份是 2099 年、网卡驱动是 2019/2012 年，排名压得住。所以第二次以后点「打开适配器」既不弹 UAC 也不重绑，实测 **10.3 秒**（其中 10 秒是往芯片灌固件 + 配 PHY 的硬件时间），日志是 `usb: adapter already on USB 3 (5 Gbit/s)` → `adapter opened in 10.36 s`。

侧栏「适配器」那一行下面有两个按钮：

* **重装驱动** —— 万一驱动真被抢走了（换了 USB 口、系统更新、别的 SDR 软件动过），点它重新检查并把 WinUSB 绑回来。已经是好状态时 0.04 秒返回「无需处理」，不会白折腾。
* **删除驱动** —— 把我们这份驱动和配套证书从系统里删掉，设备立刻回到 **Realtek 网卡**（实测回落到 `RtlWlanu`，9.9 秒），这个 USB 网卡平时可以当普通 WiFi 卡用；想继续收图传，点「重装驱动」或再点「打开适配器」就装回来。

> 手工兜底只留给程序本身起不开的情况：`tools\fix-driver.ps1`（装 / 修驱动）和 `tools\remove-driver.ps1`（删驱动）都能直接右键「使用 PowerShell 运行」，日志分别写 `tools\driver-fix.log` / `tools\driver-remove.log`。

打开成功后状态变成 `已连接 · RTL8812BU · USB3`，点「扫描」或选频道 →「守频」就有画面了。

## 3. 界面

```
┌ 画面 │ 频谱 │ 日志 ───── 扫描 守频 ─────────────── A1 5865 MHz ┐
│                                        │ 适配器：打开 / OSD 字体 │
│                                        │ 频谱刻度：模拟/DJI/HDZ  │
│        视频画面（等比居中）             │ 模式：扫描 守频 空闲    │
│        HUD：频道 频率 模式 SNR 锁定     │ 发现：扫到的图传，可点  │
│                                        │ 频道：6 段 × 8 格       │
│                                        │ 画面：梳状/平滑/分条    │
│                                        │ 信号：增益 偏调 速率…   │
└──────────────── 状态栏：提示 / 帧率 丢块 ─────────────────────┘
```

* **画面**：解码后的图像。没有信号时显示彩条占位 + 提示，不是黑屏。顶栏最右的 **全屏**（或 `F11`、双击画面）把这幅图像铺满整个屏幕，标题栏、页签、侧栏、状态栏全部收起，只剩画面和 HUD；`Esc` 或再按一次 `F11` 退回。
* **频谱**：噪声底以上的 dB 曲线、频道刻度、检出的信号（DJI 橙 / HDZero 蓝 / 数字紫 / WiFi 绿）和当前扫描位置。刻度默认是模拟的 48 个频道，侧栏「频谱刻度」既可以只标其中一段（R / F / A / B / E / L 各 8 个，频率轴不缩放），也可以切成 DJI V1/V2、O3、O4 或 HDZero 的频道；扫到的数字信号会按所在频道命名（`DJI CH3`、`DJI CH1 50M`），所在频道的刻度线同时点亮。
* **日志**：射频与解码的实时日志（同时写 `fpvDROID.log`）。
* **守频 vs 扫描**：守频锁定一个频率收图；扫描逐个频道探测，扫到的图传会出现在「发现」里并**自动守到它**（扫描前守的那个频道还在的话先回它，否则守最强的那个），点「发现」里的条目可随时切过去。

### 快捷键

| 键 | 作用 |
| --- | --- |
| `Space` | 扫描 |
| `Enter` | 守频（当前频道） |
| `←` `→` | 上一个 / 下一个频道 |
| `I` | 空闲（停止射频） |
| `1` `2` `3` | 画面 / 频谱 / 日志 |
| `F11` | 画面全屏 / 切回窗口 |
| `Esc` | 退出全屏 |
| 双击画面 | 全屏 / 退出全屏 |

命令行支持 `fpvDROID.exe --open`（启动后自动按下「打开适配器」，适合做桌面快捷方式或开机自启）、`--watch <MHz>`（启动并守这个频率）、`--scan`（打开适配器后自动扫描一次）、`--test`（跑一次合成流自检）。

设置（频道、模式、增益、速率、双天线、OSD 开关、频谱范围、频谱刻度、当前页）退出时存进 `fpvDROID.ini`，下次自动恢复。

### 信号面板里几个容易误解的开关

* **增益**：默认「自动」；往右拉是手动设增益（dB），越大越灵敏也越容易过载。
* **偏调**（offset tuning）：把本振挪开一点避免零中频直流，弱信号下更干净。
* **盲点修复**：修补 8822B 的 LA 环在特定采样率下的固定空洞。
* **应用增益**：对解码后的画面再做一次自动增益（模拟信号很暗时有用）。
* **梳状滤波 / 平滑行 / 分条推送 / 隐藏撕裂**：画质后处理，默认「分条推送 + 隐藏撕裂」。
* **录制 IQ 10s**：把原始 IQ 存到 `rec\iq.cs16`（16 bit 有符号、I/Q 交错），方便离线复现。

## 4. 常见问题

| 现象 | 原因 / 处理 |
| --- | --- |
| `没有检测到 0bda:8812/8821/8822 设备` | 网卡没插好、插在 USB2 口、或者线是充电线。换口换线。 |
| `检测到 Realtek 无线芯片…` | 设备还挂在 Realtek 原厂网卡驱动上。点「打开适配器」，程序会自动装内置 WinUSB 包并重绑（UAC 点「是」）；也可直接点侧栏的 **重装驱动**。 |
| `设备被占用或没有权限` | 有别的程序（SDR 软件、虚拟机 USB 直通、Android 端程序）占着它。关掉再打开。 |
| `固件上传超时` | 多为 USB2 口 / 劣质线。换 USB3 口和短线。 |
| `适配器已连上，但驱动拒绝为它建立通道` | 芯片型号不在当前版本的支持里，或被别的程序占着。`fpvDROID.log` 里紧跟着的 `devourer [...]` 行会写明具体原因。v1.0.1 已修掉 8822B 被判「未编译支持」的问题。 |
| USB 口明明是 3.0，设备却是 2.0（480 Mbit/s） | 8812BU 冷插默认以 USB2 枚举，这是芯片行为不是接口问题：切 USB3 要驱动写 `PAD_CTRL2` 的 `USB23_SW_MODE`，Windows 上没人替你做。v1.0.2 起程序在打开适配器时自动切换，日志出现 `Running USB bus at 5000MBit/s` 才算切成。切不过去就是口不是真 USB3、或线缺 SS 线对。 |
| 状态行写 `RTL8812BU`，日志和文档里又是 `8822B` | 同一颗芯片的两个名字。die 的 `SYS_CFG2` chip-id 是 `0x0a`（8822B，Jaguar2 2T2R 11ac），Realtek 把 WiFi-only 那一支包成 **RTL8812BU** 卖，带蓝牙的才叫 8822BU；Windows 自己的驱动对同一个 `USB\VID_0BDA&PID_B812` 也写「Realtek 8812BU Wireless LAN 802.11ac USB NIC」。界面用商品名，日志用芯片名，排查时两边对得上就行。 |
| 切完 USB3 后报 `LIBUSB_ERROR_NOT_SUPPORTED`，或驱动又变回 `netrtlwlanu.inf` | 旧版（v1.0.12 及以前）会这样：切模式让设备重新枚举一次，Windows 重新给设备排名，而我们的 WinUSB 包当时是 2012 年的，输给 Realtek 2019 年的网卡驱动。v1.0.13 把包换成自己重签的一份、驱动日期写 **2099-01-01**，排名反过来压住网卡驱动，重新枚举后仍然绑 WinUSB（真机验证过：删掉设备节点 + 重启 root hub 重枚举，设备还在我们的 `fpvdroid_b812.inf` 上）。真要再被抢，点 **重装驱动**。 |
| 每次打开都弹 UAC 正常吗 | 只有**第一次**要弹：内置 WinUSB 包得管理员权限才能装进驱动库。v1.0.13 起这份包的驱动日期是 2099 年，装好之后 Windows 不会再让网卡驱动抢回去，之后点「打开适配器」既不弹 UAC 也不重绑（日志是 `usb: adapter already on USB 3`）。真弹了，说明驱动被别的动作换掉了，点 **重装驱动** 即可。 |
| USB3 下频谱扫不完、日志刷 `short (3 of 4 parts)` / `stray bank` / `dropped` | 这是芯片 C2H 在**某些 xHCI 控制器**上楔死的已知问题（上游实测同理，同一台机上只有个别口是好的）。换机器上另一个 USB3 口（优先直连 CPU 的 Type-C / 雷电口），或外接 PCIe USB3 卡；换到好口后 `fpvDROID.log` 里不该再刷这些行。 |
| 频谱有曲线、但画面一直「未锁定」 | **先看 `fpvDROID.log` 里 `radio: watch … MHz`**：如果它不是你的频点（v1.0.3 及以前是 `watch 0.006 MHz`），那是单位 bug，升级到 v1.0.4 即修。修好后仍无画面，再依次确认：图传是否通电、频道对不对（A1=5865 等）、模拟/HDZero 模式选对、`fpvDROID.log` 里是否在刷 `stray bank` / `the chip skipped` —— 在刷就是 USB 侧收不动（见上一条）。 |
| 打开后画面只有横条 / 大半黑 | 先看 `fpvDROID.log` 里的 `status: watch` 一行：`dropped stream` / `the chip skipped` 增长很快，就是 USB 侧没跟上——试 `set FPV_URB=131072`（或 262144）再开；本版默认已是 262144。若 `sync snr` 只有个位数且越来越低，那是信号本身没了（图传没电 / 天线 / 距离），不是程序问题。 |
| 画面能出但锁的是 NTSC/PAL 反复跳 | 说明信号弱到行网格靠「fold」撑着（日志 `by the fold of the lines`）。先把图传靠近、换天线，再谈制式。 |
| 打开成功但一直没画面 | 先「扫描」确认有信号；模拟图传选「模拟接收」，HDZero 选「HDZero 接收」；确认频率对得上（A1=5865 等）。 |
| 画面卡顿、丢块数一直涨 | 降到 20 MS/s 试试，或换 USB3 口；HDZero 1080p30 对 USB3 带宽最敏感。 |
| 提示找不到 OSD 字体 | `assets\osd\BTFL_000.bmp` 丢了；从压缩包里恢复即可。 |
| 窗口在小屏上放不下 | 右侧栏可用滚轮上下滚动；窗口最小 1040×700。 |

## 5. 频道表

48 个频道，界面按 6 段 × 8 格排列，与 Betaflight / 图传的 Band-Channel 一致：

| 段 | 频率 (MHz) |
| --- | --- |
| A (Boscam A) | 5865 5845 5825 5805 5785 5765 5745 5725 |
| B (Boscam B) | 5733 5752 5771 5790 5809 5828 5847 5866 |
| E (Boscam E) | 5705 5685 5665 5645 5885 5905 5925 5945 |
| F (FatShark) | 5740 5760 5780 5800 5820 5840 5860 5880 |
| R (Raceband) | 5658 5695 5732 5769 5806 5843 5880 5917 |
| L (LowRace) | 5362 5399 5436 5473 5510 5547 5584 5621 |

## 6. 从源码构建

依赖只有两样：

```powershell
python --version                 # 3.8+（只用标准库）
pip install ziglang              # 交叉编译工具链，会带 zig 0.13+ 的 Windows 版
```

NDK **不是必需**：仓库里的 `fpvdroid-win/prebuilt/fw/*.h` 已经是从上游 MIPS 汇编生成的固件头，直接复用。只有当你要改 `wifi-sdr/src/fw/*.S` 时才需要 Android NDK r16b 的 `mipsel-linux-android-as`（设 `ANDROID_NDK_HOME` 指向它，或放到 `tools/ndk/`）。

```powershell
python fpvdroid-win\build.py            # 全量：固件 → 库 → exe
python fpvdroid-win\build.py --only dsp # 只编一组（fw libusb devourer wifi-sdr dsp radio app）
python fpvdroid-win\build.py --clean    # 清空重建
```

产物 `fpvdroid-win\dist\fpvDROID.exe`（2.65 MB，`-static -mwindows`，无 DLL 依赖）。本仓库这一份：

```
fpvDROID.exe  2,821,632 bytes
SHA256        255111EC1AEB129D5E95C4345FB292EA293C8D6FCA6264819F014601963AF366
```

## 7. 仓库结构

```
fpvDROID-windows\
  fpvdroid-win\            本次移植的工程
    build.py               构建驱动：固件汇编、各层编译、链接
    cmake_lite.py          读 devourer 的 CMakeLists，取源文件/宏（不依赖 cmake）
    include\               手写的 libusb config.h + libusb-1.0/libusb.h
    prebuilt\fw\           预生成的板载程序头（stream8822b.h / stream8822c.h）
    src\                   Windows 外壳
      app.cpp              窗口、工具栏、画面/频谱/日志、右侧面板、INI、快捷键
      radio_host.cpp       把 kp::Radio 包成后台线程 + 帧缓冲 + 状态轮询
      ui.cpp/.h            即时模式自绘控件（按钮/开关/滑条/chip）、雅黑字体缓存
      json_lite.h          手写 JSON 解析（status_json / spectrum_json）
    dist\                  可直接运行的目录（exe + assets + 截图 + tools）
      tools\fix-driver.ps1 装 / 修 WinUSB 绑定（内置包在 tools\winusb\）
      tools\remove-driver.ps1  删掉这份 WinUSB 包，设备回到 Realtek 网卡
      tools\winusb\        自签的 WinUSB 包（inf + cat + cer，DriverVer 2099）
  third_party\
    fpvDROID\              kepyur/fpvDROID 的 native 代码（钉在 3f0a1c1）+ patches\
    wifi-sdr\              snokvist/wifi-sdr（钉在 6b70d22）
      external\devourer\   OpenIPC/devourer（钉在 80f0284，只保留 8822B 编译到的 .c）
    libusb\                libusb 1.0.28
```

## 8. 移植要点

上游是 Android 工程（NDK + Gradle + JNI + POSIX 线程），这台机器上也没有 MSVC / CMake / make。做法是**不改上游源码**，用一个 Python 构建脚本 + zig 交叉编译到 `x86_64-windows-gnu`，把三处平台相关的地方在生成期处理掉：

1. **板载 MIPS 固件**：wifi-sdr 的 `stream8822b.S` 用 MIPS16e2 指令（`lui rX,imm`、32 位 `li`），而能拿到的 binutils 2.25 汇编器不认（LLVM 也没有 MIPS16 汇编器）。`build.py` 里的 `e1_downgrade()` 把 `lui` 展开成 `li + sll 16`、把 `LI32` 宏改成低寄存器可用序列，再用 `mipsel-linux-android-as` 汇编、`objcopy -O binary` 出字节数组；常量拼接已用 `objdump` 逐条核对（`li s0,32800; sll s0,16; addiu s0,4096` = 0x80201000）。
2. **radio 层的 `thread_placement.cpp`**：整文件是 POSIX（`pthread.h` / `sched.h` / `getpriority` / `gettid`），编译时生成一份补丁副本，`boost_thread` 换成 `SetThreadPriority(THREAD_PRIORITY_TIME_CRITICAL)`。
3. **libusb**：`libusbi.h` 无条件 `#include <config.h>`，MinGW 下要自己提供 `include/config.h`（`PLATFORM_WINDOWS`、`ENABLE_LOGGING`、`PRINTF_FORMAT` 等），且必须排在 `libusb/msvc` 之前，否则会命中 msvc 那个只会 `#error` 的守卫头。

4. **devourer 的 CMake 派生开关**：`DEVOURER_JAGUAR2`（共享 Jaguar2 HAL）不是 `option()`，而是 CMakeLists 里由 `DEVOURER_JAGUAR2_8822B OR _8821C` 推导出来的 `set()`；只传芯片级开关时，`cmake_lite` 读不到这条推导，共享 HAL 的源文件与 `DEVOURER_HAVE_JAGUAR2` 一起丢失——现象是芯片 ID 认出 0x0a 却被 `CreateRadio` 判「Jaguar2 support not compiled in」并返回空指针，界面只显示 `CreateRadio failed`。`build.py` 现在三个 umbrella（JAGUAR2 / JAGUAR3 / KESTREL）都显式传值。

界面部分是新写的 Win32 自绘（per-monitor v2 DPI、1240×920 居中、侧栏可滚动、雅黑字体缓存、GDI+ 无关），另外补了 `probe_rtl()`：用 libusb 枚举 `0bda:8812/8813/8814/8821/8822`，把 `LIBUSB_ERROR_NOT_SUPPORTED` 区分成「有芯片但没 WinUSB 驱动」和「根本没插设备」两种提示。

## 9. 已知限制

* **真机已验收（v1.0.14，打开耗时）**：驱动已就绪时点「打开适配器」，日志 `Timing: dlfw at 79 ms` → `mac_cfg+bbrf at 85 ms` → `phy table command split: bb=1440 agc=480 rf=812` → `phy_tables at 2163 ms` → `set_channel at 3065 ms` → `lck at 3376 ms` → `iqk at 3611 ms` → `adapter opened in 3.89 s`。三次复测 3.89 / 3.88 / 4.22 s；v1.0.13 同机同口是 10.36 s。
* **真机已验收（v1.0.13，内置驱动）**：把四个覆盖 `0bda:b812` 的驱动包全删掉（模拟全新机器），点「打开适配器」→ 日志 `adapter is on the "RtlWlanu" driver - requesting admin up front` → `driver helper started` → `no WinUSB INF ... installing the bundled one` → `bundled package took the adapter - WinUSB is bound`（4.2 s）→ `adapter opened in 16.31 s`；再点一次是 `already on USB 3` + `10.36 s`。点「删除驱动」→ 4 个包与证书删除、`scan-devices` 后设备回落 `RtlWlanu`（9.9 s）。
* **真机已验收（v1.0.3，冷插全自动）**：把设备打回「被 `netrtlwlanu.inf` 占着 + USB2」的原始状态，再以 `--open` 启动，日志依次是 `21:29:16 switching it to USB 3` → `21:29:18 driver helper started` → `21:29:23` / `21:29:37` 两次 `rebinding: class=Net -> oem269.inf` → `21:29:44 now: class=USBDevice` → `21:29:50 RTL8822B, USB 3, fastest continuous rate 40.0 MS/s`，全程除一次 UAC 外无人工干预。
* **真机已验收（v1.0.2）**：在 `0bda:b812`（8822B cut=3，UMC，2T2R）上跑通固件下发、IQK、RX 使能，状态栏 `已连接 · RTL8822B`；`fpvDROID.log` 有 `Running USB bus at 5000MBit/s` 与 `RTL8822B, USB 3, fastest continuous rate 40.0 MS/s`，即链路真的到了 USB3 / 40 MS/s。
* **C2H 楔死（host 相关，未解决）**：该验收机在 USB3 下仍刷 `short (3 of 4 parts)` / `stray bank`（长度错、内容全 0），频次约每秒数十到数百块，频谱一遍都扫不完。上游 `HANDOVER.md` 记载同一现象只出现在特定的 xHCI 控制器上（同一台机换口即好）。**这不是 fpvDROID 的软件 bug，也不是 USB 口速率没协商上**，换口 / 换控制器是当前唯一验证过的解法。
* **固件是源码级降级产物**：与官方 mips16e2 汇编出来的字节可能不同（常量拼接已核对），射频行为需实测确认。
* 只做了 8822B 主线；8822C/8822E 未验证。
* 没有录制视频文件（只存 IQ）；没有 AV 输出 / 眼镜模式；没有多网卡同时收。
* **DJI 只识别、不解码**：频谱页能认出 DJI（V1/V2、O3、O4）的数字图传信号并把它对到频道上，但不会出画面，也不能守频。DJI 的图传是加密的，上游 `dsp/digital.h` 写明了 *Nothing is decoded*；要画面只能用 DJI 自己的眼镜 / APP。HDZero 是能解码的，那是另一条链路（`HDZero 接收`）。

## 10. 变更记录

### v1.0.15（2026-12-13）

* 修：**频谱页的模拟刻度显示不全**——原来 48 个频道只露出 `A1` `E5` `E6` `E7` `E8` 五个。两个原因叠在一起：`fpv_channels()` 是**按波段落**返回的（A1–A8、B1–B8、E…、F…、R…、L1–L8），而画标签的循环从左往右做「和前一个留够 6 px」的判断，乱序时后一个频道的 x 常常落在前一个左边，被判成「已经盖住了」直接丢掉；剩下挤在一行里的标签又比槽位宽，只能隔三四个留一个。
* 修：先**按频率排序**再画，标签真正沿轴单向推进；一行放不下就往下一行落，最多三行。DJI 的 `40M` 这类宽标签不再把旁边的 `CH2` 挤掉（O3 模式现在 4 个频道齐全）。
* 加：模拟刻度多了一排 **R / F / A / B / E / L 与「全部」**（对应 Android 版图上那排波段按钮）。**频率轴不变**，仍是全段 5360–5960 MHz——切波段只决定标哪 8 个频道，各频段的干扰位置照样看得见；选择写入 `fpvDROID.ini` 的 `spec_band`。
* 改：「全部」视图用 8 px 标签，并允许标签相对刻度左右微调 ±6 px 避让，48 个频道全部标注；单波段和 DJI/HDZero（最多 20 个）仍用 9 px、3 px 间隙。频谱图底部预留从 26 px 加到 48 px。
* 不改行为：打开耗时、驱动包、速率、解码、扫描、守频、全屏都和 v1.0.14 一样。

### v1.0.14（2026-12-13）

* 修：**打开适配器从 10.4 秒降到 3.9–4.2 秒**。真机上给 `bring_up()` 插了六个阶段计时，瓶颈全在 PHY 表下发：`phy_tables` 一项就 7.5–7.8 s。再往里分段，18 批 `cfg_param` 里每批真正下载只要 0.5–1.5 ms、发 H2C 0.06–0.19 ms，剩下的 262 ms 全花在 `wait_h2c_drained()` 里——那个循环拿 `H2C_HEAD == H2C_READ_ADDR` 当"固件回放完了"的判据，可在 WinUSB 这条路上两个指针几乎立刻就相等，于是它每次都跑满 `timeout` 上限空转。
* 改：这个等待改成**按墙钟计时**（环境变量 `WSDR_SETTLE_MS` 可调，默认 30 ms/批），真正的完成判据交给紧随其后的 BB 回读。2700 多条表一条没少（日志 `command split: bb=1440 agc=480 rf=812`），`set_channel`、LCK、IQK 全部照旧。
* 修：**BB 回读校验不再误杀整轮 offload**。原来 200 次轮询都读不回写入值就判定"固件没回放"，整轮退回逐条直接写——实测那条路要 45–84 秒。但很多表寄存器写下去后立刻被硬件改写（`0x1b80` 永远读回 `0x4`），读不回是正常现象。现在只记一条 `warn` 继续跑。
* 加：`fpvDROID.log` 里打开流程留了阶段计时（`Timing: dlfw / mac_cfg+bbrf / phy_tables / set_channel / lck / iqk`）和每批 `cfgparam batch N: dl=… h2c=… settle=…`，下次再慢可以直接看是哪一段。
* 不改行为：驱动包、速率、解码、频谱、扫描、守频、全屏、DJI 刻度和 v1.0.13 完全一样。真机复测 3 次：3.89 s / 3.88 s / 4.22 s（含 USB3 协商），日志 `RTL8822B, USB 3, 40.0 MS/s`。

### v1.0.13（2026-12-13）

* 加：**驱动包随软件走，新用户不用再装 Zadig**。压缩包里带上我们自己签的 WinUSB 包 `tools\winusb\fpvdroid_b812.inf`（+ `.cat` + `.cer`）。第一次点「打开适配器」发现系统里没有能用的包时，脚本先把自己的证书装进 Root/TrustedPublisher，再 `pnputil /add-driver /install` 把包装进去并绑到设备上，全程一次 UAC。旧版只能重绑系统里**已有**的包，全新机器必须先用 Zadig 做一次。
* 加：**驱动日期改成 2099-01-01**，让 WinUSB 的排名压过 Realtek 网卡驱动。以前用的 libwdi 包是 2012 年的，输给网卡驱动的 2019 年，于是每次设备重枚举都可能被抢走；现在重新枚举后仍然绑我们的包（真机验证：删设备节点 + 重启 root hub 重枚举，`InfPath` 还是 `oem269.inf`）。改日期会让原 `.cat` 的哈希失效，所以整包重签：`makecat` 生成 cat + 自签代码签名证书 `CN=fpvDROID WinUSB (0bda:b812)`（有效期到 2046）签名，`signtool verify /pa` 通过。
* 加：侧栏适配器下面两个按钮 **重装驱动** / **删除驱动**。前者跑 `tools\fix-driver.ps1`（已就绪时 0.04 s 空操作），后者跑新增的 `tools\remove-driver.ps1`：删掉所有覆盖 `0bda:b812` 的驱动包（含 Zadig 留下的 libwdi 2012 包）、删证书、`scan-devices`，设备立刻回到 Realtek 网卡（实测 `RtlWlanu`，9.9 s）。
* 修：`fpvDROID.log` 以前写在**进程当前目录**，用快捷方式或别的程序拉起时会跑到别处。现在固定写在 exe 旁边。
* 改：`tools\fix-driver.ps1` 在找不到可用 INF 时不再打印「去装 Zadig」，而是直接装内置包；设备已绑 WinUSB 但绑的不是我们这份时，会升级成 2099 这份。
* 不改行为：解码、频谱、扫描、守频、全屏、DJI 刻度全部和 v1.0.12 一样。

### v1.0.12（2026-12-13）

* 修：**打开适配器太慢**。`tools\fix-driver.ps1` 以前用 `Get-PnpDevice` / `Get-PnpDeviceProperty` 问设备挂在哪个驱动上——这台机器上每次要 20 秒以上，UAC 点完还得干等，全流程 10 秒左右。现在改为直接读 `HKLM\SYSTEM\CurrentControlSet\Enum\USB\VID_0BDA&PID_B812` 的 `Service`/`ClassGUID`（约 1 毫秒），WinUSB 的 INF 路径也缓存到 `tools\winusb-inf.txt`；重绑成功后改为轮询（50 ms 一步）而不是固定睡 0.9 秒。**整个脚本从 20 秒级降到 0.6 秒**（实测 637 ms，含 PowerShell 冷启动）。
* 修：**提前申请管理员权限**。程序打开适配器前先读同一个注册表键，发现设备在网卡驱动上就立刻弹 UAC，不再先试一次必然失败的 open、也不再先把芯片切到 USB3（那一步会让设备再被抢一次）。
* 修：重试节奏 700 ms × 60 次 → 200 ms × 200 次；USB2→USB3 轮询 250 ms × 20 → 100 ms × 30，且**只尝试一次**（以前每次重试都会再跑一遍最多 5 秒的切换）。
* 修：`probe_rtl()` 现在认识 `0x0bda/0xb812`（以前只认 8812/8821/8822 那批 PID，所以插着 8812BU 也会说"没有检测到设备"）。
* 改：安装文档从「三步」变「两步」——换驱动不再是用户要做的步骤，UAC 点「是」就行；`修复驱动.bat` 降为自动重绑失败时的兜底。
* 加：`fpvDROID.log` 里记一行 `usb: adapter opened in X.XX s`，出问题好对照。
* 不改行为：驱动绑定目标、速率、扫描、守频、全屏、DJI 刻度全部和 v1.0.11 一样。

### v1.0.11（2026-12-14）

* 改：适配器那一行原来显示芯片的真身 `RTL8822B`，改成市面上和 Windows 驱动都在用的 **`RTL8812BU`**。两者是同一个东西：这颗 die 的 `SYS_CFG2` chip-id 是 `0x0a`（8822B，Jaguar2 2T2R 11ac），Realtek 把 WiFi-only 的那一支包成 RTL8812BU 卖，带蓝牙的才叫 8822BU；设备管理器里同一个 `USB\VID_0BDA&PID_B812` 写的就是「Realtek 8812BU Wireless LAN 802.11ac USB NIC」。日志里仍然记 8822B，排查时对得上驱动。
* 不改行为：驱动、速率、扫描守频全和 v1.0.10 一样。

### v1.0.10（2026-12-14）

* 修：**扫描扫到图传以后，界面不跟着走**。radio 其实已经守到扫到的那个载波（日志里是 `scan: done, 1 pilot(s) ... watching` 接 `watch 5658.292 MHz`，画面也在跑），可界面上还是扫描开始时那个频道：HUD 左上角、右上角、频道高亮、「发现」全都不动，看着就像根本没切。现在面板跟着 radio 的真实守频走，扫描一结束就守到它找到的最强图传、自动跳回画面页，状态栏提示「扫描到 R1 5658.3 MHz，已守频」。
* 修：**点「发现」里的条目，画面出来了但左上角数值不变**。那一条调的是扫描测出来的真实载波（`5658.29` 这种，不是频道表上整的 5658），原来只把 radio 切过去，面板里的频道号还留在原地。现在点它，HUD、状态栏、频道高亮一起跟上，并把这个频率记成当前守频。
* 频率显示改成一位小数（`5658.3 MHz`），扫描测出来的偏个零点几兆也看得出来；点频道格子或按「守频」则回到频道表上的整频率。
* 实测：真网卡扫描 → 结束自动守 R1 `5658.3 MHz`、R1 格子高亮、画面 38.7 fps；点 A2 格子 → `A2 5845.0 MHz`；点「发现」里的 R1 → 回到 `R1 5658.3 MHz` 且画面恢复 39.6 fps。

### v1.0.9（2026-12-13）

* 加：**画面全屏**（对齐手机版那个全屏）。顶栏「守频」右边多了 **全屏** 按钮，也可以按 **F11**、或在画面上 **双击**。全屏时标题栏、页签、侧栏、状态栏全部收起来，只剩画面和左上角的频率/模式 HUD，右下角一行淡色提示写着怎么退。退法：**Esc**、再按 F11，或再双击一次。窗口会回到进入前的尺寸和位置。
* 修：构建脚本不跟踪头文件依赖。改过 `ui.h` 之后只重编了 `app.cpp`，`ui.cpp` 还按旧的结构体布局编，两边对 `Ui` 的字段位置差了 4 个字节，于是所有按钮和滑块的命中全部失灵（画面、键盘这些不经过控件层的还能用）。现在每个 .o 都依赖它能看到的全部头文件，改头文件会连带重编。
* 验证：真鼠标点「全屏」→ 1920×1080 纯画面；Esc 回到 1258×967；双击进、双击出、F11 进、F11 出都通；全屏在副屏上也贴在当前显示器上。

### v1.0.8（2026-12-13）

* 修：**侧栏滚下去以后，点控件全都偏一行**。原来滚轮是移动绘制原点（`SetViewportOrgEx`）把内容推上去的，控件的矩形还留在未滚动的位置，命中测试又按未滚动坐标算，所以滚多少就点偏多少。现在改成把滚动量并进布局的起始 y：绘制和命中用的是同一套屏幕坐标，滚到哪里就点在哪里。滚到底的边界也按同一处内容高度收口。
* 修：**增益滑块拖不动**（其它滑块同理）。控件的拖动判定要求 `ui.down` 为真，而它从来没有被赋值过——鼠标按住的状态只存在窗口里，滑块永远进不了拖动状态。现在每帧把按键状态同步给控件层，松手那一帧也应用一次最终位置再结束拖动，所以拖到哪就停在哪。
* 验证：真鼠标拖增益从「自动」到 46 dB；侧栏下滚约 60 px 后点 `O3` / `HDZ` 正常切换刻度（状态栏与频谱刻度同步），切页面、切频道均无偏移。

### v1.0.7（2026-12-13）

* 加：**频谱页的刻度可以切成数字图传的频道**（对应 Android 版的 `ChannelSystem`）。侧栏适配器下面新增「频谱刻度」：`模拟` / `V1V2` / `O3` / `O4` / `HDZ`。选 DJI V1/V2 时频谱底部按 DJI 八通道打刻度并标名（CH1 5660、CH2 5695、CH3 5735、CH4 5770、CH5 5805、CH6 5878、CH7 5914、CH8 5839），外加四个 50M 宽通道（CH1/CH2/CH3/CH8 50M）；O3 是 5768.5 / 5804.5 / 5839.5 加 40M 5794.5；O4 是 5768.5 / 5789.5 / 5814.5 加 40/60M 5794.5；HDZ 是 HDZero 的 20 个频道（L1–L8 / R1–R8 / E1 / F1 / F2 / F4）。频率与命名照 Android 版 `Plans.kt`。
* 加：**扫到的数字信号按所在频道命名**。信号中心落进某频道 ±5 MHz 就拼上频道名（`DJI CH3`、`DJI CH1 50M`），30 MHz 以上按宽通道对号（DJI 把同一个频率在宽窄两种模式下编成不同号）；该频道的刻度线同时点亮。识别仍是上游 `dsp/digital.cpp`（2.5 ms TDD 帧 + 12–31 MHz 平顶），**不解码、不可守频**——DJI 加密，守过去只有黑屏，这一点与上游一致。
* 加：`fpvDROID.ini` 记住 `spec_system`。
* 改：频谱底部刻度标签遇到同频的宽窄通道只画一个，不再出现 `CH2CH3M` 这样的叠字。

### v1.0.6（2026-12-12）

* 修：**扫描扫得到信号却永远判「不是视频」，于是「发现」一直空、也不会自动守频**。扫描每一步只抓 150 ms 的 IQ（冷启动，无历史），在 Windows 上这段数据的行网格会不断 `re-phase`，`lock_recent`（最近两场里自己找到 hsync 的行所占比例）几乎恒为 0 —— 日志是 `hump +7.43 MHz (8.2 MHz wide, 24.6 dB) -> no video NTSC lock 0.01`，而同频守频时能到 `lock 0.96`。现在判定加了一条与锁定无关的证人：**只要这一步的采集认出了标准行周期（NTSC 63.55 µs / PAL 64.0 µs）且峰宽在 3–14 MHz 之间，就按「是模拟图传」计入**。实测同一台机器：`scan: 5650.0 MHz hump +7.81 MHz (7.8 MHz wide, 22.2 dB) -> VIDEO NTSC (6000000 smp, 1 acq 1326 lines 7 fld, line 63.55 us)` → `scan: done, 1 pilot(s)` → 自动 `watch 5658.450 MHz` → 画面 `NTSC 59 fps 彩色`。
* 改：每个扫描步的采集从 90 ms 加长到 150 ms（约 2300 行），丢块重试从 8 次放宽到 20 次 —— 宁可多等一会儿，也尽量不拿带洞的片段去做同步判定。
* 加：扫描日志补上诊断字段（样本数、acquire 次数、行数、场数、行周期、sync SNR），下次遇到别的工况能直接看出卡在哪一环。
* 加：命令行 `--scan`（打开适配器后自动扫描一次），方便脚本化验证。

### v1.0.5（2026-12-12）

* 修：**Windows 上每次 C2H 传输只问 16 KiB，主机来不及回收，芯片一直跳块**（`the chip skipped N bank(s) it was too late for` / `short (3 of 4 parts)` / `stray bank`）。Windows 的 WinUSB 后端每完成一次传输的开销远大于 Linux 的 usbfs，16 KiB 一个 URB 撑不住 20/40 MS/s。现在默认 **256 KiB** 一次，实测同一台机器同一端口：丢块从 50 秒 15950 降到 3750（128 KiB）到 1950（256 KiB），`rephase` 从 5933 降到 8，画面从「只有噪声」变成可以认出的彩色图传画面。
* 加：环境变量 `FPV_URB` 可改这个值（16384 – 2097152），用来在别的机器上找最合适的点。

### v1.0.4（2026-12-12）

* 修：**守频/扫描把 MHz 当 Hz 传给了射频层**。`kp::Radio::watch/scan` 收的是 Hz，Win32 外壳传的是 MHz，于是每次守频实际调到 `0.006 MHz`（日志里的 `radio: watch 0.006 MHz`）——频谱正常是因为它走的是另一条 `sweep` 路径（那里已经乘过 1e6），所以现象就是「频谱有曲线、画面永远没信号」。现在 `RadioHost::scan/watch` 统一在边界乘 1e6，日志变成 `radio: watch 5732.000 MHz at 20 MS/s`。
* 加：命令行 `--watch <MHz>`（启动并守频）与 `--test`（跑一次合成流测试）。

### v1.0.3（2026-12-12）

* 加：**「打开适配器」自带驱动自愈**。打开失败于 `LIBUSB_ERROR_NOT_SUPPORTED` 时，程序以管理员身份起 `tools\fix-driver.ps1 -Watch 35`，助手每 600 ms 检查一次设备 class，只要不是 `USBDevice` 就重绑 WinUSB；程序侧同时每 700 ms 重试、最多 60 次（`NOT_SUPPORTED / ERROR_IO / NOT_FOUND / NO_DEVICE / ACCESS / BUSY / PIPE` 都按瞬时错误处理），重绑一完成就自动连上。不再需要「点开 → 被网卡驱动抢走 → 双击 bat → 再点开」。
* 加：命令行参数 `--open`，启动即打开适配器（配合快捷方式/自启）。
* 改：`fix-driver.ps1` 增加 `-Watch <秒>` 监视模式，与手动双击 `修复驱动.bat` 的单次模式共用同一份脚本。
* 改：`build.py` 链接 `-lshell32`（`ShellExecuteExW`）。

### v1.0.2（2026-12-12）

* 加：**打开适配器时自动把 8812BU 从 USB2 切到 USB3**（`ensure_superspeed()`，等设备以 SuperSpeed 重新枚举，最多 5 秒）；已经是 USB3 就只记一行日志。日志新增 `usb:` 前缀的切换过程。
* 加：`修复驱动.bat` / `tools\fix-driver.ps1` —— 切模式后 Windows 常把设备交给 Realtek 网卡驱动，双击一键绑回 WinUSB，结果写 `tools\driver-fix.log`。
* 改：`连接失败（LIBUSB_ERROR_NOT_SUPPORTED）` 的中文提示直接指向 `修复驱动.bat`。

### v1.0.1（2026-12-12）

* 修：真 8822B 打开失败（`CreateRadio failed`）。根因是构建脚本漏传 devourer 的 `DEVOURER_JAGUAR2` umbrella 开关，共享 Jaguar2 HAL 未被编译，芯片被误判为「不支持」。
* 改：`-mwindows` 程序没有 stderr，devourer 的诊断行原本全部丢弃；现在把 stderr 重定向进 `fpvDROID.log`，失败时日志里有完整原因（锁 / 芯片 ID / 固件步骤）。
* 改：`CreateRadio failed` 现在有中文解释，不再原样回显英文。

### v1.0.0（2026-12-12）

* 首个可运行版本：Windows 原生移植、单 exe、模拟 + HDZero + 频谱仪。

## 11. 许可与来源

* 上游：[Auburn/fpvDROID](https://github.com/Auburn/fpvDROID)（fork 自 [kepyur](https://github.com/gilankpam/kepyur)）、[snokvist/wifi-sdr](https://github.com/snokvist/wifi-sdr)、[OpenIPC/devourer](https://github.com/OpenIPC/devourer)、[libusb](https://libusb.info/)。
* **devourer 是 GPLv2**，本 exe 静态链接了它，因此本仓库的 Windows 外壳与构建脚本同样以 **GPL-2.0** 发布（见 `LICENSE`），并在这里提供完整对应源码。
* libusb 是 LGPL-2.1（静态链接），`third_party/libusb/COPYING` 为其许可证；如需替换该库，改 `build.py` 里的 libusb 源清单重新链接即可。
* 收 FPV 图传请遵守当地无线电法规；本程序只接收，不发射。
