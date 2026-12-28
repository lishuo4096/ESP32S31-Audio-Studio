# ESP32-S31 Audio Studio

English | [简体中文](README_CN.md)

**Native, ultra-lightweight Windows desktop companion for the [ESP32-S31 Dual-Mode Hi-Res Bluetooth Audio Dongle](https://github.com/lishuo4096/ESP32S31-BT-Audio-Dongle).**

Built with C++20 Win32 + Microsoft Edge WebView2 + driverless WinUSB, **ESP32-S31 Audio Studio** gives you full real-time control over Classic A2DP / LE Audio dual-mode codecs, paired headphones, live modular floating-point DSP, battery telemetry, CLI diagnostics, and one-click USB IAP firmware updates — while collapsing to **~3.5 MB RAM (0 WebView2 background processes)** in the system tray when closed.

---

## 🖼️ UI Showcase

| Device Selection (Multi-Dongle TX / RX) | Dual-Mode Bluetooth & Codec Control |
| :---: | :---: |
| ![Device Selection](screenshots/01_devices.png) | ![Bluetooth & Codec](screenshots/02_bluetooth.png) |

| Monochrome Codec Capability Badges | Modular DSP V2.3 Signal Chain |
| :---: | :---: |
| ![Codec Capabilities](screenshots/03_codec_caps.png) | ![DSP Signal Chain](screenshots/04_dsp_rack.png) |

### Interactive 10-Band Cytomic TPT-SVF PEQ (Widescreen)
![10-Band PEQ Bode Plot](screenshots/05_dsp_peq_full.jpg)

| Driverless WinUSB CLI Console | Appearance, Tray & Portable Autostart |
| :---: | :---: |
| ![CLI Console](screenshots/06_console.png) | ![Settings General](screenshots/07_settings_general.png) |

### One-Click WinUSB IAP Firmware Updater
<p align="center">
  <img src="screenshots/08_settings_iap.png" alt="WinUSB IAP Firmware Updater" width="680"/>
</p>

---

## ✨ Key Highlights

- **Zero-Driver WinUSB Direct Link (No COM Contention)**
  - Connects directly to MS OS 2.0 WinUSB Bulk endpoints (`VID 0x303A / PID 0x7001` TX, `PID 0x7002` RX, `VID 0x1209 / PID 0x31B0` Factory IAP) with zero manual driver installation on Windows 10/11.
  - Reads authentic USB `iProduct` strings directly from hardware (`#1` / `#2` deduplication for multi-dongle setups) and leaves the USB CDC serial port completely free for external terminal tools.
- **Full Dual-Mode Bluetooth & Codec Control (Classic A2DP + BLE Audio)**
  - Supports **LDAC** (HQ 990k / SQ 660k / MQ 330k), **LHDC-V5** (256k–1000k / ABR), **aptX HD / aptX / aptX LL**, **AAC-LC** (custom 24–320 kbps CBR/VBR + Force bitrate override, *Alternative A2DP Driver* style), **SBC / SBC-XQ** (custom bitpool & Dual-Channel), and **LE Audio LC3 / LC3plus-HR (48/96 kHz, TWS 2-CIS)**.
  - Unified **LE Audio Dual-Mode toggle** on the headset card, monochrome high-contrast codec capability badges, paired device memory list with right-click forget, modal scan/pair drawer, and live AVRCP / BLE VCP absolute volume readout.
  - **System Tray Battery Hover**: Displays live connected headset battery percentage (BLE GATT BAS `0x180F` priority with passive HFP AG fallback) when hovering the tray icon.
- **9-Module Visual Modular DSP V2.3 Rack (Live Zero-Glitch Control)**
  - Drag-and-drop reorderable, duplicatable (multi-instance) effect slots with real-time signal chain display (`PC Name (USB) → DSP Slots → Codec Logo (BT 5.4 / LE Audio) → Headset`).
  - Interactive vector visualizations for every module:
    1. **10-Band PEQ** (Cytomic TPT-SVF, 8 filter types, draggable Bode plot + multi-PEQ combined response curve + AutoEQ text import)
    2. **Gain / Balance / M-S Width** (interactive stereo width fan diagram + mono fold / polarity)
    3. **BS2B Crossfeed** (headphone natural crossfeed curve + presets)
    4. **Waves MaxxBass Virtual Bass** (subsonic HPF cutoff + envelope-normalized 2nd/3rd/4th harmonic bar visualization)
    5. **Harmonic Exciter** (Tube Even / Tape Odd / High-Freq Air curves)
    6. **ISO-226 Dynamic Loudness** (volume-linked real-time contour curve)
    7. **True-RMS Compressor** (transfer curve + live GR meter)
    8. **Multi-Band DRC** (Full / 2-Band / 3-Band Butterworth 12 dB & LR4 24 dB crossovers + interactive transfer curve & live operating point)
    9. **1.5 ms True Lookahead Limiter** (ceiling transfer curve + live GR meter)
  - Live dual-core CPU load & DSP latency bar (`Core 0` BT + DSP / `Core 1` Codec, 85% amber / 95% red threshold, hover for MHz / die temperature / encode us / peaks).
  - Click-free **Save to Flash** (NVS) + JSON preset export/import.
- **True Zero-Overhead Tray & Portable Autostart**
  - Borderless light Fluent UI with bilingual **中文 / English** live switching and 3 themes (Mint / Mist Blue / Graphite).
  - Closing the window **destroys the WebView2 runtime completely** (`0` `msedgewebview2.exe` processes, main process ~3.5 MB working set) while keeping the tray icon and battery monitor alive.
  - Built-in **Portable-Friendly Autostart** (`HKCU\...\Run --minimized`, no UAC/Admin required) that automatically updates its registry path if you move the portable folder.
- **Built-in CLI Console & Driverless USB IAP Firmware Updater**
  - Direct WinUSB interactive console (including low-level BLE ASCS scan/debug commands) and one-click `.bin` flashing into the 3 MB OTA slots (`ota_0` / `ota_1`) with automatic reboot into Factory IAP (`0x1209:0x31B0`).

---

## 📦 Installation & Usage

### Option 1: Portable ZIP (Recommended)
1. Download `ESP32S31_Audio_Studio_v1.0.0_Portable_win64.zip` from [Releases](https://github.com/lishuo4096/ESP32S31-Audio-Studio/releases).
2. Extract anywhere and double-click `ESP32S31_Audio_Studio.exe`.
3. *(Optional)* In **Settings**, enable **Launch at Windows Startup** to boot silently into the system tray (`--minimized`).

> **Requirements:** Windows 10 (1903+) or Windows 11 x64. Microsoft Edge WebView2 Runtime is pre-installed on Windows 11 and modern Windows 10.

### Option 2: Build from Source (MinGW-w64)
The repository is **100% self-contained** (includes WinUSB protocol headers in `proto/` and WebView2 headers/loader in `third_party/webview2/`).

```powershell
# Compile ESP32S31_Audio_Studio.exe (requires MinGW-w64 g++ with C++20)
.\build.ps1

# Or build & package Portable Win64 ZIP into dist/
.\package_portable.ps1

# Optional: build per-user Inno Setup 6 installer (no admin required)
iscc .\installer.iss
```

---

## 📁 Project Structure

```text
ESP32S31-Audio-Studio/
├── main_webview.cpp          # Win32 borderless host, WebView2 bridge, tray lifecycle, HKCU autostart
├── s31_usb_link.h/.cpp       # Multi-device WinUSB transport (TX/RX/IAP), binary protocol & IAP flasher
├── json_mini.h               # Zero-dependency lightweight JSON parser/serializer
├── ui/index.html             # Single-file responsive WebView2 UI (5-rail nav, 9 DSP visualizers, i18n)
├── proto/                    # Synced firmware binary control & IAP protocol headers
│   ├── s31_ctrl_proto.h
│   └── s31_iap_proto.h
├── third_party/webview2/     # Microsoft Edge WebView2 C++ header & loader DLL
├── build.ps1                 # Embeds ui/index.html & compiles static-runtime Win64 executable
├── package_portable.ps1      # Builds & packages standalone Portable ZIP
└── installer.iss             # Optional Inno Setup 6 per-user installer script
```

---

## 🔗 Companion Firmware Repository

- **Dongle Firmware (TX / RX / Factory IAP Bootloader):** [lishuo4096/ESP32S31-BT-Audio-Dongle](https://github.com/lishuo4096/ESP32S31-BT-Audio-Dongle)

---

## 📄 License

Project source code is released under the [MIT License](LICENSE).  
Microsoft Edge WebView2 SDK components under `third_party/webview2/` are subject to the Microsoft WebView2 License (`third_party/webview2/LICENSE.txt`).
