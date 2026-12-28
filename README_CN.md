# ESP32-S31 Audio Studio

[English](README.md) | 简体中文

**[ESP32-S31 经典蓝牙 + BLE Audio 双模全编解码音频适配器](https://github.com/lishuo4096/ESP32S31-BT-Audio-Dongle) 的原生 Windows 极简桌面控制中心。**

基于 **C++20 Win32 + Microsoft Edge WebView2 + 免驱 WinUSB** 架构构建，完整覆盖双模蓝牙连接与全编解码精调、9 模块可视化浮点 DSP V2.3 机架、耳机电量托盘监控、交互式 CLI 终端以及一键免拆 USB IAP 固件升级；关闭窗口缩入系统托盘时**彻底销毁 WebView2 进程**，后台常驻内存仅 **~3.5 MB**。

---

## 🖼️ 界面预览

| 设备选择（TX / RX 多设备热切换） | 双模蓝牙与全编解码控制 |
| :---: | :---: |
| ![设备选择](screenshots/01_devices.png) | ![蓝牙与编码](screenshots/02_bluetooth.png) |

| 黑白高对比度耳机编码能力 | 模块化 DSP V2.3 实时信号链 |
| :---: | :---: |
| ![耳机编码能力](screenshots/03_codec_caps.png) | ![DSP 信号链](screenshots/04_dsp_rack.png) |

### 10 段 Cytomic TPT-SVF 参数均衡可视化（宽屏视图）
![10 段 PEQ 伯德图](screenshots/05_dsp_peq_full.jpg)

| 免驱 WinUSB 交互式 CLI 控制台 | 外观、零内存托盘与便携开机自启 |
| :---: | :---: |
| ![CLI 控制台](screenshots/06_console.png) | ![系统设置](screenshots/07_settings_general.png) |

### 一键免拆 WinUSB IAP 固件升级
<p align="center">
  <img src="screenshots/08_settings_iap.png" alt="WinUSB IAP 固件升级" width="680"/>
</p>

---

## ✨ 核心特性

- **免驱 WinUSB 直连（零串口抢占）**
  - 通过 MS OS 2.0 免驱 WinUSB Bulk 通道直连设备（TX `VID 0x303A / PID 0x7001`、RX `PID 0x7002`、Factory IAP `VID 0x1209 / PID 0x31B0`），Windows 10/11 插上即用。
  - 直接读取设备真实 USB 产品名（多台同型设备自动追加 `#1` / `#2`），完全不占用 USB CDC 调试串口。
- **双模蓝牙与全编解码管理（Classic A2DP + BLE Audio）**
  - 完整支持 **LDAC**（HQ 990k / SQ 660k / MQ 330k）、**LHDC-V5**（256k–1000k / ABR）、**aptX HD / aptX / aptX LL**、**AAC-LC**（类 *Alternative A2DP Driver* 灵活 24–320 kbps CBR/VBR 与 Force 突破耳机上限）、**SBC / SBC-XQ**（自定义 Bitpool 与双声道），以及 **LE Audio LC3 / LC3plus-HR（48/96 kHz，TWS 双耳 2-CIS）**。
  - 统一 **低功耗蓝牙音频（LE Audio）双模一键切换开关**、纯黑白高对比度编解码能力徽标、已配对记忆列表（支持右键遗忘）、弹窗式扫描配对，以及实时 AVRCP / BLE VCP 绝对音量显示。
  - **托盘悬停电量显示**：鼠标悬停托盘图标自动显示当前耳机电量（优先 BLE GATT BAS `0x180F`，自动降级至被动 HFP AG）。
- **9 模块可视化浮点 DSP V2.3 机架（实时无爆音调音）**
  - 支持最多 8 个槽位**自由拖拽排序、多实例复制、单块旁路**，顶部直观展示实时链路（`电脑名 (USB) → DSP 槽位 → 实时黑白编码 Logo (BT 5.4 / LE Audio) → 耳机名`）。
  - 全模块矢量图形可视化：
    1. **10 段参数均衡 PEQ**（Cytomic TPT-SVF，8 种滤波形态，节点直接拖拽调频/增益、滚轮调 Q 值、多 PEQ 叠加总曲线、支持 AutoEQ 文本导入）
    2. **增益 / 平衡 / M-S 声场**（扇形声场宽度图、单声道合并、左右反相）
    3. **BS2B 耳机交叉馈送**（自然听感频响曲线 + 经典预设）
    4. **Waves MaxxBass 虚拟低音**（次声波保护高通曲线 + 包络归一化 2/3/4 次谐波能量柱状图）
    5. **谐波激励器**（电子管偶次 / 磁带奇次 / 高频空气感三模式）
    6. **ISO-226 动态等响度**（联动 Windows / 耳机实时播放音量的动态补偿曲线）
    7. **True-RMS 压缩器**（软拐点传输曲线 + 实时 GR 衰减表）
    8. **多段分频 DRC**（全频 / 2 分频 / 3 分频，Butterworth 12 dB 与 LR4 24 dB 相位对齐分频 + 实时电平工作点）
    9. **1.5 ms 真前瞻限幅器**（零过冲天花板曲线 + 实时 GR 表）
  - 右上角集成 **双核 CPU 与 DSP 耗时监控条**（85% 琥珀黄 / 95% 红色预警，悬停查看 `Core 0 / Core 1` 职责、主频、结温、编码/DSP 耗时与输入输出峰值）。
  - 支持 **保存到 Flash（无爆音淡出/静音/淡入写入 NVS）** 与 JSON 预设导入/导出。
- **极致轻量：托盘真零 WebView2 + 便携开机自启**
  - 无边框极简浅色界面（支持中文 / English 无刷新切换，薄荷绿 / 晨雾蓝 / 极简石墨三套主题，精准适配任务栏不遮挡）。
  - 点击关闭缩入托盘时**彻底销毁 WebView2 子进程**（`0` 个 `msedgewebview2.exe` 进程，主进程常驻仅 **~3.5 MB**），单击托盘秒级唤醒。
  - **免管理员绿色开机自启动**：通过当前用户注册表 `HKCU\...\Run` 附加 `--minimized` 静默启动至托盘；移动便携目录后再次打开自动更新路径。
- **内置 CLI 控制台与免拆 USB IAP 固件升级**
  - 内置 WinUSB 交互终端（收纳底层 BLE ASCS 扫描等高级调试命令）与一键免拆刷机，支持向双 3 MB OTA 槽位直接写入 TX / RX 固件。

---

## 📦 获取与运行

### 方式一：绿色便携版（推荐）
1. 前往 [Releases](https://github.com/lishuo4096/ESP32S31-Audio-Studio/releases) 下载 `ESP32S31_Audio_Studio_v1.0.0_Portable_win64.zip`。
2. 解压至任意目录，双击 `ESP32S31_Audio_Studio.exe` 即可使用（Win10/11 免装驱动）。
3. *(可选)* 在 **系统设置** 中勾选 **开机静默启动到托盘**（支持命令行参数 `--minimized`）。

> **运行环境**：Windows 10（1903+）或 Windows 11 64 位。Windows 11 及新版 Windows 10 已内置 Microsoft Edge WebView2 Runtime。

### 方式二：从源码编译（MinGW-w64）
本仓库 **100% 独立自包含**（已内置 `proto/` 通信协议头与 `third_party/webview2/` 头文件和加载器，无需拉取固件仓库即可编译）：

```powershell
# 编译 ESP32S31_Audio_Studio.exe（需 MinGW-w64 g++，支持 C++20）
.\build.ps1

# 或一键编译并打包 Win64 便携 ZIP 至 dist/
.\package_portable.ps1

# 可选：使用 Inno Setup 6 生成免管理员安装包
iscc .\installer.iss
```

---

## 📁 目录结构

```text
ESP32S31-Audio-Studio/
├── main_webview.cpp          # Win32 无边框宿主、WebView2 桥接、托盘生命周期、HKCU 开机自启、UTF-8 安全截断
├── s31_usb_link.h/.cpp       # 多设备 WinUSB 通信层（TX/RX/IAP）、二进制协议与 IAP 刷机
├── json_mini.h               # 零依赖轻量 JSON 解析/序列化
├── ui/index.html             # 单文件响应式 WebView2 界面（5 视图导航、9 模块矢量 DSP、双语 i18n）
├── proto/                    # 与固件同步的 WinUSB 控制与 IAP 协议头文件
│   ├── s31_ctrl_proto.h
│   └── s31_iap_proto.h
├── third_party/webview2/     # Microsoft Edge WebView2 C++ 头文件与加载器 DLL
├── build.ps1                 # 自动嵌入 ui/index.html 并静态链接生成 Win64 可执行文件
├── package_portable.ps1      # 自动编译并打包便携版 ZIP
└── installer.iss             # 可选 Inno Setup 6 免管理员安装脚本
```

---

## 🔗 配套固件仓库

- **Dongle 固件仓库（TX / RX / Factory IAP Bootloader）：** [lishuo4096/ESP32S31-BT-Audio-Dongle](https://github.com/lishuo4096/ESP32S31-BT-Audio-Dongle)

---

## 📄 开源协议

本项目源码采用 [MIT License](LICENSE) 开源。  
`third_party/webview2/` 目录下的 Microsoft Edge WebView2 组件遵循其附带的微软许可协议（`third_party/webview2/LICENSE.txt`）。
