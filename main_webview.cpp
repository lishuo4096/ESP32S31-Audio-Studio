/*
 * ESP32-S31 Audio Studio — Native C++20 Win32 + WebView2 + WinUSB Host App
 *
 * Key Architecture:
 *  - Alternative A2DP Driver Fluent white-on-light-gray UI rendered in WebView2
 *  - Multi-device WinUSB direct link: TX (0x31B4), RX (0x31B6), IAP Bootloader (0x31B0)
 *  - Unified Modular Slot-Based DSP V2 (8 freely reorderable/duplicatable slots)
 *  - True Ultra-Low-RAM System Tray Resident Mode:
 *      Closing the window hides to System Tray AND destroys ICoreWebView2Controller
 *      + ICoreWebView2Environment so Chromium child processes exit (~6 MB resident RAM).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <objbase.h>
#include <dwmapi.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <queue>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "third_party/webview2/WebView2.h"
#include "s31_usb_link.h"
#include "json_mini.h"
#include "ui_html_embed.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

static constexpr UINT WM_APP_TRAY    = WM_APP + 1;
static constexpr UINT WM_APP_POST_JS = WM_APP + 2;
static constexpr UINT WM_APP_WAKE    = WM_APP + 3;
static constexpr UINT WM_APP_WINCTL  = WM_APP + 4;
static constexpr UINT WM_APP_TRAYTIP = WM_APP + 5;
static constexpr UINT ID_TRAY_OPEN   = 4001;
static constexpr UINT ID_TRAY_EXIT   = 4002;

static const wchar_t *kWndClass = L"S31AudioStudioWebView";
static const wchar_t *kAppTitle = L"ESP32-S31 Audio Studio";

/* ---- UTF-8 / UTF-16 helpers ---- */
static std::string wide_to_utf8(const std::wstring &w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::string fmt_bda(const uint8_t bda[6]) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
    return buf;
}

static bool parse_bda(const std::string &s, uint8_t out[6]) {
    unsigned v[6] = {0};
    if (std::sscanf(s.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x",
                    &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)v[i];
    return true;
}

static std::string cod_category_zh(uint32_t cod) {
    uint32_t major = (cod >> 8) & 0x1Fu;
    uint32_t minor = (cod >> 2) & 0x3Fu;
    if (major == 4u) {
        switch (minor) {
            case 1: return "可穿戴耳机";
            case 2: return "免提设备";
            case 4: return "麦克风";
            case 5: return "扬声器";
            case 6: return "头戴式耳机";
            case 7: return "便携音频";
            case 8: return "车载音频";
            case 10: return "Hi-Fi 音频";
            default: return "蓝牙音频";
        }
    }
    if (major == 2u) return "手机";
    if (major == 1u) return "电脑";
    return "蓝牙设备";
}

static std::string exe_dir_utf8() {
    wchar_t path[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring w(path);
    size_t pos = w.find_last_of(L"\\/");
    if (pos != std::wstring::npos) w.resize(pos);
    return wide_to_utf8(w);
}

static std::wstring exe_dir_wide() {
    wchar_t path[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring w(path);
    size_t pos = w.find_last_of(L"\\/");
    if (pos != std::wstring::npos) w.resize(pos);
    return w;
}

static std::string get_pc_computer_name_utf8() {
    wchar_t buf[MAX_COMPUTERNAME_LENGTH + 2] = {0};
    DWORD sz = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(buf, &sz) && sz > 0) {
        return wide_to_utf8(std::wstring(buf, sz));
    }
    return "Windows PC";
}

static std::wstring get_webview_udf_dir() {
    wchar_t appdata[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appdata))) {
        std::wstring d = std::wstring(appdata) + L"\\ESP32S31_Audio_Studio";
        CreateDirectoryW(d.c_str(), nullptr);
        d += L"\\WebView2";
        CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }
    return exe_dir_wide() + L"\\WebView2Data";
}

/* ---- Create a crisp Fluent blue audio-wave HICON in memory ---- */
static HICON create_app_icon() {
    const int W = 32, H = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = W;
    bi.bV5Height      = -H;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000;
    bi.bV5GreenMask   = 0x0000FF00;
    bi.bV5BlueMask    = 0x000000FF;
    bi.bV5AlphaMask   = 0xFF000000;

    void *bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO *>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) return LoadIconW(nullptr, IDI_APPLICATION);

    auto *px = static_cast<uint32_t *>(bits);
    const int bars[5] = {8, 16, 22, 14, 10};
    const int bx[5]   = {6, 11, 16, 21, 26};
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float dx = (x - 15.5f) / 14.5f;
            float dy = (y - 15.5f) / 14.5f;
            float r2 = dx * dx + dy * dy;
            /* Rounded square badge (#0067C0 -> #0078D4 gradient) */
            float ax = std::fabs(x - 15.5f), ay = std::fabs(y - 15.5f);
            float rx = std::max(0.0f, ax - 10.5f), ry = std::max(0.0f, ay - 10.5f);
            float dist = std::sqrt(rx * rx + ry * ry);
            if (dist <= 4.5f) {
                uint8_t a = (dist > 3.5f) ? (uint8_t)((4.5f - dist) * 255.0f) : 255u;
                uint8_t r = 0;
                uint8_t g = (uint8_t)(103 + (y * 18) / H);
                uint8_t b = (uint8_t)(192 + (y * 20) / H);
                /* White equalizer bars */
                bool is_bar = false;
                for (int k = 0; k < 5; k++) {
                    if (std::abs(x - bx[k]) <= 1 && std::abs(y - 16) <= bars[k] / 2) {
                        is_bar = true;
                        break;
                    }
                }
                if (is_bar) { r = 255; g = 255; b = 255; }
                px[y * W + x] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            } else {
                (void)r2;
                px[y * W + x] = 0;
            }
        }
    }
    HBITMAP hMask = CreateBitmap(W, H, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hMask;
    ii.hbmColor = hColor;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

/* ---- DSP V2 JSON Serialization ---- */
/* Safe UTF-8 truncation to at most max_bytes without splitting multi-byte characters.
 * Sets *had_corrupt = true if the input contained truncated/invalid UTF-8 tail bytes. */
static std::string utf8_safe_trunc(const char *src, size_t src_len, size_t max_bytes, bool *had_corrupt = nullptr) {
    if (had_corrupt) *had_corrupt = false;
    std::string out;
    out.reserve(std::min(src_len, max_bytes));
    size_t i = 0;
    while (i < src_len && src[i] != '\0') {
        unsigned char c = static_cast<unsigned char>(src[i]);
        size_t clen = 0;
        if (c < 0x80u) {
            clen = 1;
        } else if ((c & 0xE0u) == 0xC0u && c >= 0xC2u) {
            clen = 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            clen = 3;
        } else if ((c & 0xF8u) == 0xF0u && c <= 0xF4u) {
            clen = 4;
        } else {
            if (had_corrupt) *had_corrupt = true;
            break;
        }
        if (i + clen > src_len) {
            if (had_corrupt) *had_corrupt = true;
            break;
        }
        bool ok = true;
        for (size_t k = 1; k < clen; k++) {
            if ((static_cast<unsigned char>(src[i + k]) & 0xC0u) != 0x80u) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            if (had_corrupt) *had_corrupt = true;
            break;
        }
        if (out.size() + clen > max_bytes) break;
        out.append(src + i, clen);
        i += clen;
    }
    return out;
}

static std::string dspv2_to_json(const s31_dspv2_cfg_t &c) {
    std::ostringstream o;
    o << "{"
      << "\"master_enable\":" << (c.master_enable ? "true" : "false") << ","
      << "\"preamp_db\":" << jmini::f_str(c.preamp_db) << ","
      << "\"sample_rate_hz\":" << c.sample_rate_hz << ","
      << "\"slots\":[";
    uint8_t cnt = (c.slot_count <= S31_DSPV2_MAX_SLOTS) ? c.slot_count : S31_DSPV2_MAX_SLOTS;
    for (uint8_t i = 0; i < cnt; i++) {
        if (i) o << ",";
        const auto &sl = c.slots[i];
        bool had_corrupt = false;
        std::string lbl = utf8_safe_trunc(sl.label, 12, 11, &had_corrupt);
        /* If firmware NVS held an old half-truncated UTF-8 label (e.g. "动态等\xE5\x93"),
         * emit empty label so the UI cleanly falls back to the full localized module name. */
        if (had_corrupt) lbl.clear();
        o << "{"
          << "\"type\":" << (int)sl.type << ","
          << "\"enabled\":" << (sl.enabled ? "true" : "false") << ","
          << "\"uid\":" << (int)sl.uid << ","
          << "\"flags\":" << (int)sl.flags << ","
          << "\"label\":" << jmini::esc(lbl) << ","
          << "\"p\":{";
        switch (sl.type) {
            case S31_MOD_PEQ: {
                o << "\"bands\":[";
                for (int b = 0; b < (int)S31_DSPV2_PEQ_BANDS; b++) {
                    if (b) o << ",";
                    const auto &bd = sl.p.peq.bands[b];
                    o << "{\"enabled\":" << (bd.enabled ? "true" : "false")
                      << ",\"type\":" << (int)bd.type
                      << ",\"freq_hz\":" << jmini::f_str(bd.freq_hz)
                      << ",\"gain_db\":" << jmini::f_str(bd.gain_db)
                      << ",\"q\":" << jmini::f_str(bd.q) << "}";
                }
                o << "]";
                break;
            }
            case S31_MOD_GAIN:
                o << "\"gain_db\":" << jmini::f_str(sl.p.gain.gain_db)
                  << ",\"balance\":" << jmini::f_str(sl.p.gain.balance)
                  << ",\"width\":" << jmini::f_str(sl.p.gain.width)
                  << ",\"mono_fold\":" << (sl.p.gain.mono_fold ? "true" : "false")
                  << ",\"invert_l\":" << (sl.p.gain.invert_l ? "true" : "false")
                  << ",\"invert_r\":" << (sl.p.gain.invert_r ? "true" : "false");
                break;
            case S31_MOD_CROSSFEED:
                o << "\"cutoff_hz\":" << jmini::f_str(sl.p.crossfeed.cutoff_hz)
                  << ",\"feed_db\":" << jmini::f_str(sl.p.crossfeed.feed_db)
                  << ",\"preset\":" << (int)sl.p.crossfeed.preset;
                break;
            case S31_MOD_VBASS:
                o << "\"cutoff_hz\":" << jmini::f_str(sl.p.vbass.cutoff_hz)
                  << ",\"drive\":" << jmini::f_str(sl.p.vbass.drive)
                  << ",\"mix\":" << jmini::f_str(sl.p.vbass.mix)
                  << ",\"subsonic_hz\":" << jmini::f_str(sl.p.vbass.subsonic_hz);
                break;
            case S31_MOD_EXCITER:
                o << "\"freq_hz\":" << jmini::f_str(sl.p.exciter.freq_hz)
                  << ",\"drive\":" << jmini::f_str(sl.p.exciter.drive)
                  << ",\"mix\":" << jmini::f_str(sl.p.exciter.mix)
                  << ",\"mode\":" << (int)sl.p.exciter.mode;
                break;
            case S31_MOD_LOUDNESS:
                o << "\"strength\":" << jmini::f_str(sl.p.loudness.strength)
                  << ",\"ref_db\":" << jmini::f_str(sl.p.loudness.ref_db)
                  << ",\"bass_max_db\":" << jmini::f_str(sl.p.loudness.bass_max_db)
                  << ",\"treb_max_db\":" << jmini::f_str(sl.p.loudness.treb_max_db);
                break;
            case S31_MOD_COMP:
                o << "\"thresh_db\":" << jmini::f_str(sl.p.comp.thresh_db)
                  << ",\"ratio\":" << jmini::f_str(sl.p.comp.ratio)
                  << ",\"attack_ms\":" << jmini::f_str(sl.p.comp.attack_ms)
                  << ",\"release_ms\":" << jmini::f_str(sl.p.comp.release_ms)
                  << ",\"makeup_db\":" << jmini::f_str(sl.p.comp.makeup_db)
                  << ",\"knee_db\":" << jmini::f_str(sl.p.comp.knee_db);
                break;
            case S31_MOD_LIMITER:
                o << "\"ceil_db\":" << jmini::f_str(sl.p.limiter.ceil_db)
                  << ",\"release_ms\":" << jmini::f_str(sl.p.limiter.release_ms)
                  << ",\"soft_mode\":" << (sl.p.limiter.soft_mode ? "true" : "false");
                break;
            case S31_MOD_DRC:
                o << "\"mode\":" << (int)sl.p.drc.mode
                  << ",\"xover_order\":" << (int)sl.p.drc.xover_order
                  << ",\"active_band\":" << (int)sl.p.drc.active_band
                  << ",\"xover_f1_hz\":" << jmini::f_str(sl.p.drc.xover_f1_hz)
                  << ",\"xover_q1\":" << jmini::f_str(sl.p.drc.xover_q1)
                  << ",\"xover_f2_hz\":" << jmini::f_str(sl.p.drc.xover_f2_hz)
                  << ",\"xover_q2\":" << jmini::f_str(sl.p.drc.xover_q2)
                  << ",\"bands\":[";
                for (int b = 0; b < 3; b++) {
                    if (b) o << ",";
                    const auto &db = sl.p.drc.band[b];
                    o << "{\"enabled\":" << (db.enabled ? "true" : "false")
                      << ",\"pregain_db\":" << jmini::f_str(db.pregain_db)
                      << ",\"thresh_db\":" << jmini::f_str(db.thresh_db)
                      << ",\"ratio\":" << jmini::f_str(db.ratio)
                      << ",\"attack_ms\":" << jmini::f_str(db.attack_ms)
                      << ",\"release_ms\":" << jmini::f_str(db.release_ms)
                      << ",\"knee_db\":" << jmini::f_str(db.knee_db)
                      << ",\"makeup_db\":" << jmini::f_str(db.makeup_db) << "}";
                }
                o << "]";
                break;
            default:
                break;
        }
        o << "}}";
    }
    o << "]}";
    return o.str();
}

static bool json_to_dspv2(const jmini::Value &v, s31_dspv2_cfg_t &c) {
    if (!v.is_object()) return false;
    std::memset(&c, 0, sizeof(c));
    c.magic         = S31_DSPV2_MAGIC;
    c.version       = S31_DSPV2_VER;
    c.master_enable = v.boolean("master_enable", false) ? 1u : 0u;
    c.preamp_db     = (float)v.num("preamp_db", 0.0);
    c.sample_rate_hz= (uint32_t)v.i64("sample_rate_hz", 48000);
    const auto &arr = v.get("slots");
    if (!arr.is_array()) return false;
    size_t n = std::min<size_t>(arr.arr.size(), S31_DSPV2_MAX_SLOTS);
    c.slot_count = (uint8_t)n;
    for (size_t i = 0; i < n; i++) {
        const auto &sv = arr.arr[i];
        auto &sl = c.slots[i];
        sl.type    = (uint8_t)sv.i64("type", 0);
        sl.enabled = sv.boolean("enabled", true) ? 1u : 0u;
        sl.uid     = (uint8_t)sv.i64("uid", (int64_t)(i + 1));
        sl.flags   = (uint8_t)sv.i64("flags", 0);
        std::string lbl = utf8_safe_trunc(sv.str("label", "").c_str(), sv.str("label", "").size(), sizeof(sl.label) - 1);
        std::memset(sl.label, 0, sizeof(sl.label));
        std::memcpy(sl.label, lbl.data(), lbl.size());
        const auto &p = sv.get("p");
        switch (sl.type) {
            case S31_MOD_PEQ: {
                const auto &ba = p.get("bands");
                if (ba.is_array()) {
                    size_t bn = std::min<size_t>(ba.arr.size(), S31_DSPV2_PEQ_BANDS);
                    for (size_t b = 0; b < bn; b++) {
                        const auto &bv = ba.arr[b];
                        sl.p.peq.bands[b].enabled = bv.boolean("enabled", true) ? 1u : 0u;
                        sl.p.peq.bands[b].type    = (uint8_t)bv.i64("type", 0);
                        sl.p.peq.bands[b].freq_hz = (float)bv.num("freq_hz", 1000.0);
                        sl.p.peq.bands[b].gain_db = (float)bv.num("gain_db", 0.0);
                        sl.p.peq.bands[b].q       = (float)bv.num("q", 1.0);
                    }
                }
                break;
            }
            case S31_MOD_GAIN:
                sl.p.gain.gain_db   = (float)p.num("gain_db", 0.0);
                sl.p.gain.balance   = (float)p.num("balance", 0.0);
                sl.p.gain.width     = (float)p.num("width", 1.0);
                sl.p.gain.mono_fold = p.boolean("mono_fold", false) ? 1u : 0u;
                sl.p.gain.invert_l  = p.boolean("invert_l", false) ? 1u : 0u;
                sl.p.gain.invert_r  = p.boolean("invert_r", false) ? 1u : 0u;
                break;
            case S31_MOD_CROSSFEED:
                sl.p.crossfeed.cutoff_hz = (float)p.num("cutoff_hz", 700.0);
                sl.p.crossfeed.feed_db   = (float)p.num("feed_db", 4.5);
                sl.p.crossfeed.preset    = (uint8_t)p.i64("preset", 1);
                break;
            case S31_MOD_VBASS:
                sl.p.vbass.cutoff_hz   = (float)p.num("cutoff_hz", 90.0);
                sl.p.vbass.drive       = (float)p.num("drive", 0.8);
                sl.p.vbass.mix         = (float)p.num("mix", 0.35);
                sl.p.vbass.subsonic_hz = (float)p.num("subsonic_hz", 25.0);
                break;
            case S31_MOD_EXCITER:
                sl.p.exciter.freq_hz = (float)p.num("freq_hz", 3500.0);
                sl.p.exciter.drive   = (float)p.num("drive", 0.6);
                sl.p.exciter.mix     = (float)p.num("mix", 0.25);
                sl.p.exciter.mode    = (uint8_t)p.i64("mode", 0);
                break;
            case S31_MOD_LOUDNESS:
                sl.p.loudness.strength    = (float)p.num("strength", 0.6);
                sl.p.loudness.ref_db      = (float)p.num("ref_db", -20.0);
                sl.p.loudness.bass_max_db = (float)p.num("bass_max_db", 7.5);
                sl.p.loudness.treb_max_db = (float)p.num("treb_max_db", 4.0);
                break;
            case S31_MOD_COMP:
                sl.p.comp.thresh_db  = (float)p.num("thresh_db", -18.0);
                sl.p.comp.ratio      = (float)p.num("ratio", 3.0);
                sl.p.comp.attack_ms  = (float)p.num("attack_ms", 12.0);
                sl.p.comp.release_ms = (float)p.num("release_ms", 140.0);
                sl.p.comp.makeup_db  = (float)p.num("makeup_db", 3.0);
                sl.p.comp.knee_db    = (float)p.num("knee_db", 6.0);
                break;
            case S31_MOD_LIMITER:
                sl.p.limiter.ceil_db    = (float)p.num("ceil_db", -0.5);
                sl.p.limiter.release_ms = (float)p.num("release_ms", 60.0);
                sl.p.limiter.soft_mode  = p.boolean("soft_mode", true) ? 1u : 0u;
                break;
            case S31_MOD_DRC: {
                sl.p.drc.mode        = (uint8_t)p.i64("mode", 0);
                sl.p.drc.xover_order = (uint8_t)p.i64("xover_order", 0);
                sl.p.drc.active_band = (uint8_t)p.i64("active_band", 0);
                sl.p.drc.xover_f1_hz = (float)p.num("xover_f1_hz", 220.0);
                sl.p.drc.xover_q1    = (float)p.num("xover_q1", 0.707);
                sl.p.drc.xover_f2_hz = (float)p.num("xover_f2_hz", 2500.0);
                sl.p.drc.xover_q2    = (float)p.num("xover_q2", 0.707);
                const auto &ba = p.get("bands");
                for (int b = 0; b < 3; b++) {
                    auto &db = sl.p.drc.band[b];
                    if (ba.is_array() && (size_t)b < ba.arr.size()) {
                        const auto &bv = ba.arr[b];
                        db.enabled    = bv.boolean("enabled", true) ? 1u : 0u;
                        db.pregain_db = (float)bv.num("pregain_db", 0.0);
                        db.thresh_db  = (float)bv.num("thresh_db", -18.0);
                        db.ratio      = (float)bv.num("ratio", 3.0);
                        db.attack_ms  = (float)bv.num("attack_ms", 5.0);
                        db.release_ms = (float)bv.num("release_ms", 120.0);
                        db.knee_db    = (float)bv.num("knee_db", 4.0);
                        db.makeup_db  = (float)bv.num("makeup_db", 0.0);
                    } else {
                        db.enabled    = 1u;
                        db.pregain_db = 0.0f;
                        db.thresh_db  = -18.0f;
                        db.ratio      = 3.0f;
                        db.attack_ms  = 5.0f;
                        db.release_ms = 120.0f;
                        db.knee_db    = 4.0f;
                        db.makeup_db  = 0.0f;
                    }
                }
                break;
            }
            default:
                break;
        }
    }
    return true;
}

/* ---- Dynamic WebView2Loader.dll signature ---- */
typedef HRESULT (STDAPICALLTYPE *PFN_CreateCoreWebView2EnvironmentWithOptions)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions *environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *environmentCreatedHandler);

/* ---- Forward declaration ---- */
class StudioApp;

/* ---- Lightweight COM Handler Templates (MinGW-w64 compatible) ---- */
template <typename Iface, typename Fn>
class ComHandler final : public Iface {
public:
    ComHandler(REFIID iid, Fn fn) : iid_(iid), fn_(std::move(fn)) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == iid_) {
            *ppv = static_cast<Iface *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    template <typename... Args>
    HRESULT invoke_impl(Args... args) { return fn_(args...); }

protected:
    std::atomic<LONG> ref_{1};
    IID iid_;
    Fn fn_;
};

class EnvHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    using Fn = std::function<HRESULT(HRESULT, ICoreWebView2Environment *)>;
    explicit EnvHandler(Fn fn) : fn_(std::move(fn)) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *>(this);
            AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT r, ICoreWebView2Environment *env) override { return fn_(r, env); }
private:
    std::atomic<LONG> ref_{1};
    Fn fn_;
};

class CtrlHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    using Fn = std::function<HRESULT(HRESULT, ICoreWebView2Controller *)>;
    explicit CtrlHandler(Fn fn) : fn_(std::move(fn)) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *>(this);
            AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT r, ICoreWebView2Controller *c) override { return fn_(r, c); }
private:
    std::atomic<LONG> ref_{1};
    Fn fn_;
};

class MsgHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    using Fn = std::function<HRESULT(ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *)>;
    explicit MsgHandler(Fn fn) : fn_(std::move(fn)) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler) {
            *ppv = static_cast<ICoreWebView2WebMessageReceivedEventHandler *>(this);
            AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2 *s, ICoreWebView2WebMessageReceivedEventArgs *a) override {
        return fn_(s, a);
    }
private:
    std::atomic<LONG> ref_{1};
    Fn fn_;
};

static std::wstring get_settings_file_path() {
    wchar_t appdata[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appdata))) {
        std::wstring d = std::wstring(appdata) + L"\\ESP32S31_Audio_Studio";
        CreateDirectoryW(d.c_str(), nullptr);
        return d + L"\\settings.json";
    }
    return exe_dir_wide() + L"\\settings.json";
}

/* ---- Portable-Friendly Per-User Windows Autostart (HKCU\...\Run, No UAC) ---- */
static constexpr const wchar_t *kRunRegPath  = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr const wchar_t *kRunValueKey = L"ESP32S31AudioStudio";

static std::wstring get_exe_full_path_wide() {
    wchar_t buf[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring();
}

static std::wstring build_autostart_cmd() {
    std::wstring exe = get_exe_full_path_wide();
    if (exe.empty()) return std::wstring();
    return L"\"" + exe + L"\" --minimized";
}

static bool get_autostart_enabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t val[1024] = {0};
    DWORD sz = sizeof(val);
    DWORD type = 0;
    LSTATUS st = RegQueryValueExW(hKey, kRunValueKey, nullptr, &type, reinterpret_cast<LPBYTE>(val), &sz);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && val[0] != L'\0');
}

static bool set_autostart_enabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = build_autostart_cmd();
        if (cmd.empty()) {
            RegCloseKey(hKey);
            return false;
        }
        DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
        st = RegSetValueExW(hKey, kRunValueKey, 0, REG_SZ,
                            reinterpret_cast<const BYTE *>(cmd.c_str()), bytes);
    } else {
        st = RegDeleteValueW(hKey, kRunValueKey);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS);
}

/* If autostart is enabled and user moved the portable folder, silently refresh the path */
static void sync_autostart_path_if_enabled() {
    if (get_autostart_enabled()) {
        set_autostart_enabled(true);
    }
}

/* ---- Main Application Controller ---- */
class StudioApp {
public:
    bool init(HINSTANCE hInst, bool start_minimized = false) {
        hInst_ = hInst;
        hIcon_ = create_app_icon();

        /* Load WebView2Loader.dll from exe directory */
        std::wstring dll_path = exe_dir_wide() + L"\\WebView2Loader.dll";
        hWv2Dll_ = LoadLibraryW(dll_path.c_str());
        if (!hWv2Dll_) hWv2Dll_ = LoadLibraryW(L"WebView2Loader.dll");
        if (hWv2Dll_) {
            pfnCreateEnv_ = reinterpret_cast<PFN_CreateCoreWebView2EnvironmentWithOptions>(
                GetProcAddress(hWv2Dll_, "CreateCoreWebView2EnvironmentWithOptions"));
        }
        if (!pfnCreateEnv_) {
            MessageBoxW(nullptr, L"未找到 WebView2Loader.dll，请确保它与主程序位于同一目录。",
                        kAppTitle, MB_ICONERROR | MB_OK);
            return false;
        }

        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = s_wnd_proc;
        wc.hInstance     = hInst_;
        wc.hIcon         = hIcon_;
        wc.hIconSm       = hIcon_;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kWndClass;
        RegisterClassExW(&wc);

        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        int ww = std::min(1120, sw - 80);
        int wh = std::min(740, sh - 80);
        int wx = (sw - ww) / 2;
        int wy = (sh - wh) / 2;

        /* Borderless frameless Fluent window (LX Music aesthetic) with resize & Aero snap */
        hwnd_ = CreateWindowExW(
            0, kWndClass, kAppTitle,
            WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
            wx, wy, ww, wh, nullptr, nullptr, hInst_, this);
        if (!hwnd_) return false;

        /* Native Windows 11 rounded corners + subtle DWM drop shadow */
        BOOL dark = FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        MARGINS margins = {0, 0, 0, 1};
        DwmExtendFrameIntoClientArea(hwnd_, &margins);

        setup_tray();
        load_app_settings();
        sync_autostart_path_if_enabled();
        start_worker();
        if (start_minimized) {
            /* Silent autostart: stay hidden in system tray (~3.5 MB RAM, zero WebView2 overhead) */
            shown_tray_tip_ = true;
            ShowWindow(hwnd_, SW_HIDE);
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
            enqueue_request("{\"id\":0,\"cmd\":\"tray_probe_battery\"}");
        } else {
            ShowWindow(hwnd_, SW_SHOWNORMAL);
            SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            UpdateWindow(hwnd_);
            create_webview();
        }
        return true;
    }

    int run() {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        stop_worker();
        destroy_webview();
        remove_tray();
        usb_.close();
        if (hWv2Dll_) FreeLibrary(hWv2Dll_);
        return (int)msg.wParam;
    }

private:
    HINSTANCE hInst_ = nullptr;
    HWND      hwnd_  = nullptr;
    HICON     hIcon_ = nullptr;
    HMODULE   hWv2Dll_ = nullptr;
    PFN_CreateCoreWebView2EnvironmentWithOptions pfnCreateEnv_ = nullptr;
    NOTIFYICONDATAW nid_{};
    bool tray_added_ = false;
    bool shown_tray_tip_ = false;
    std::wstring last_tray_tip_;
    ULONGLONG last_tray_probe_ms_ = 0;
    std::atomic<bool> close_to_tray_{true};
    std::string pref_lang_  = "zh-CN";
    std::string pref_theme_ = "mint";
    std::string pc_name_    = get_pc_computer_name_utf8();
    std::string cur_display_name_;

    void load_app_settings() {
        std::wstring p = get_settings_file_path();
        HANDLE hf = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hf == INVALID_HANDLE_VALUE) return;
        DWORD sz = GetFileSize(hf, nullptr);
        if (sz > 0 && sz < 8192) {
            std::string buf(sz, '\0');
            DWORD rd = 0;
            if (ReadFile(hf, buf.data(), sz, &rd, nullptr)) {
                jmini::Value v;
                if (jmini::parse(buf, v) && v.is_object()) {
                    close_to_tray_ = v.boolean("close_to_tray", true);
                    pref_lang_     = v.str("lang", "zh-CN");
                    pref_theme_    = v.str("theme", "mint");
                }
            }
        }
        CloseHandle(hf);
    }

    void save_app_settings() {
        std::ostringstream o;
        o << "{\"close_to_tray\":" << (close_to_tray_ ? "true" : "false")
          << ",\"lang\":" << jmini::esc(pref_lang_)
          << ",\"theme\":" << jmini::esc(pref_theme_) << "}";
        std::string s = o.str();
        std::wstring p = get_settings_file_path();
        HANDLE hf = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(hf, s.data(), (DWORD)s.size(), &w, nullptr);
            CloseHandle(hf);
        }
    }

    ICoreWebView2Environment *env_  = nullptr;
    ICoreWebView2Controller  *ctrl_ = nullptr;
    ICoreWebView2            *wv_   = nullptr;
    EventRegistrationToken    msg_token_{};
    bool                      wv_creating_ = false;

    /* WinUSB & worker queue */
    S31UsbLink usb_;
    std::mutex q_mtx_;
    std::condition_variable q_cv_;
    std::queue<std::string> req_q_;
    std::atomic<bool> stop_worker_{false};
    std::atomic<bool> flashing_{false};
    std::thread worker_;

    /* Post tray tooltip update safely to UI thread */
    void update_tray_tooltip_async(const std::string &peer_name, uint8_t battery_pct) {
        if (!hwnd_ || !tray_added_) return;
        std::wstring tip;
        if (!peer_name.empty() && battery_pct <= 100u) {
            tip = L"ESP32-S31 Audio Studio · " + utf8_to_wide(peer_name) + L" " + std::to_wstring(battery_pct) + L"%";
        } else if (!peer_name.empty()) {
            tip = L"ESP32-S31 Audio Studio · " + utf8_to_wide(peer_name);
        } else {
            tip = L"ESP32-S31 Audio Studio (左键打开 / 右键退出)";
        }
        if (tip.size() > 127) tip.resize(127);
        if (tip == last_tray_tip_) return;
        last_tray_tip_ = tip;
        auto *copy = new std::wstring(tip);
        if (!PostMessageW(hwnd_, WM_APP_TRAYTIP, 0, reinterpret_cast<LPARAM>(copy))) {
            delete copy;
        }
    }

    /* Post JSON back to UI thread safely */
    void post_js_async(const std::string &json_utf8) {
        if (!hwnd_) return;
        auto *copy = new std::string(json_utf8);
        if (!PostMessageW(hwnd_, WM_APP_POST_JS, 0, reinterpret_cast<LPARAM>(copy))) {
            delete copy;
        }
    }

    void setup_tray() {
        nid_.cbSize = sizeof(nid_);
        nid_.hWnd   = hwnd_;
        nid_.uID    = 1;
        nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid_.uCallbackMessage = WM_APP_TRAY;
        nid_.hIcon  = hIcon_;
        wcsncpy(nid_.szTip, L"ESP32-S31 Audio Studio (左键打开 / 右键退出)", 127);
        tray_added_ = (Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE);
    }

    void remove_tray() {
        if (tray_added_) {
            Shell_NotifyIconW(NIM_DELETE, &nid_);
            tray_added_ = false;
        }
    }

    void minimize_to_tray() {
        ShowWindow(hwnd_, SW_HIDE);
        destroy_webview();
        /* Close USB handle while minimized? Keep closed or open: closing avoids any idle USB activity! */
        usb_.close();
        /* Trim working set so Task Manager immediately reflects ~5-8 MB footprint */
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        if (tray_added_ && !shown_tray_tip_) {
            shown_tray_tip_ = true;
            NOTIFYICONDATAW tip = nid_;
            tip.uFlags = NIF_INFO;
            wcsncpy(tip.szInfoTitle, L"ESP32-S31 Audio Studio 已驻留托盘", 63);
            wcsncpy(tip.szInfo, L"WebView2 界面已彻底释放，后台仅占极低内存；单击托盘图标随时恢复。", 255);
            tip.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
            Shell_NotifyIconW(NIM_MODIFY, &tip);
        }
    }

    void restore_from_tray() {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
        if (!ctrl_ && !wv_creating_) {
            create_webview();
        }
    }

    void create_webview() {
        if (ctrl_ || wv_creating_ || !pfnCreateEnv_) return;
        wv_creating_ = true;
        std::wstring udf = get_webview_udf_dir();
        auto *eh = new EnvHandler([this](HRESULT hr, ICoreWebView2Environment *env) -> HRESULT {
            if (FAILED(hr) || !env || !IsWindowVisible(hwnd_)) {
                wv_creating_ = false;
                return S_OK;
            }
            env_ = env;
            env_->AddRef();
            auto *ch = new CtrlHandler([this](HRESULT hr2, ICoreWebView2Controller *ctrl) -> HRESULT {
                wv_creating_ = false;
                if (FAILED(hr2) || !ctrl) return S_OK;
                if (!IsWindowVisible(hwnd_)) {
                    ctrl->Close();
                    return S_OK;
                }
                ctrl_ = ctrl;
                ctrl_->AddRef();
                ctrl_->get_CoreWebView2(&wv_);
                resize_webview();

                if (wv_) {
                    ICoreWebView2Settings *set = nullptr;
                    if (SUCCEEDED(wv_->get_Settings(&set)) && set) {
                        set->put_AreDefaultContextMenusEnabled(FALSE);
                        set->put_IsStatusBarEnabled(FALSE);
                        set->put_IsZoomControlEnabled(FALSE);
                        set->put_AreDevToolsEnabled(FALSE);
                        set->Release();
                    }
                    auto *mh = new MsgHandler([this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                        LPWSTR raw = nullptr;
                        if (SUCCEEDED(args->get_WebMessageAsJson(&raw)) && raw) {
                            std::string utf8 = wide_to_utf8(raw);
                            CoTaskMemFree(raw);
                            enqueue_request(utf8);
                        }
                        return S_OK;
                    });
                    wv_->add_WebMessageReceived(mh, &msg_token_);
                    mh->Release();

                    std::wstring html = utf8_to_wide(std::string(
                        reinterpret_cast<const char *>(kUiIndexHtml), kUiIndexHtmlLen));
                    wv_->NavigateToString(html.c_str());
                }
                return S_OK;
            });
            env_->CreateCoreWebView2Controller(hwnd_, ch);
            ch->Release();
            return S_OK;
        });
        pfnCreateEnv_(nullptr, udf.c_str(), nullptr, eh);
        eh->Release();
    }

    void destroy_webview() {
        wv_creating_ = false;
        if (wv_) {
            wv_->remove_WebMessageReceived(msg_token_);
            wv_->Release();
            wv_ = nullptr;
        }
        if (ctrl_) {
            ctrl_->Close();
            ctrl_->Release();
            ctrl_ = nullptr;
        }
        if (env_) {
            env_->Release();
            env_ = nullptr;
        }
    }

    void resize_webview() {
        if (!ctrl_ || !hwnd_) return;
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        ctrl_->put_Bounds(rc);
    }

    void start_worker() {
        stop_worker_ = false;
        worker_ = std::thread([this]() { worker_loop(); });
    }

    void stop_worker() {
        stop_worker_ = true;
        q_cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void enqueue_request(const std::string &json_utf8) {
        {
            std::lock_guard<std::mutex> lk(q_mtx_);
            if (req_q_.size() > 64) return; /* backpressure guard */
            req_q_.push(json_utf8);
        }
        q_cv_.notify_one();
    }

    void worker_loop() {
        while (!stop_worker_) {
            std::string raw;
            {
                std::unique_lock<std::mutex> lk(q_mtx_);
                q_cv_.wait(lk, [this]() { return stop_worker_ || !req_q_.empty(); });
                if (stop_worker_) break;
                raw = std::move(req_q_.front());
                req_q_.pop();
            }
            handle_rpc(raw);
        }
    }

    /* Ensure WinUSB connection is open (auto-connects first available if needed) */
    bool ensure_open() {
        if (usb_.is_open()) return true;
        auto devs = S31UsbLink::enumerate_devices();
        if (devs.empty()) return false;
        if (usb_.open(devs[0].path, 600)) {
            cur_display_name_ = wide_to_utf8(devs[0].display_name);
            return true;
        }
        return false;
    }

    std::string mode_from_pid(uint16_t pid) const {
        if (pid == 0x7001u || pid == 0x31B4u) return "tx";
        if (pid == 0x7002u || pid == 0x31B6u) return "rx";
        if (pid == 0x31B0u) return "iap";
        return "unknown";
    }

    void handle_rpc(const std::string &raw) {
        jmini::Value req;
        if (!jmini::parse(raw, req) || !req.is_object()) return;
        int64_t id = req.i64("id", 0);
        std::string cmd = req.str("cmd", "");

        auto reply = [&](bool ok, const std::string &body_json) {
            std::ostringstream o;
            o << "{\"id\":" << id << ",\"ok\":" << (ok ? "true" : "false")
              << ",\"data\":" << (body_json.empty() ? "null" : body_json) << "}";
            post_js_async(o.str());
        };

        if (flashing_ && cmd != "list_devices" && cmd.rfind("win_", 0) != 0) {
            reply(false, "{\"err\":\"正在刷写固件\"}");
            return;
        }

        /* ---- Native Frameless Window Controls ---- */
        if (cmd == "win_drag") {
            PostMessageW(hwnd_, WM_APP_WINCTL, 1, 0);
            reply(true, "{}");
            return;
        }
        if (cmd == "win_min") {
            PostMessageW(hwnd_, WM_APP_WINCTL, 2, 0);
            reply(true, "{}");
            return;
        }
        if (cmd == "win_max") {
            PostMessageW(hwnd_, WM_APP_WINCTL, 3, 0);
            reply(true, "{}");
            return;
        }
        if (cmd == "win_close") {
            PostMessageW(hwnd_, WM_APP_WINCTL, close_to_tray_ ? 4 : 5, 0);
            reply(true, "{}");
            return;
        }
        if (cmd == "win_exit") {
            PostMessageW(hwnd_, WM_APP_WINCTL, 5, 0);
            reply(true, "{}");
            return;
        }
        if (cmd == "win_resize") {
            PostMessageW(hwnd_, WM_APP_WINCTL, 10, (LPARAM)req.i64("edge", 0));
            reply(true, "{}");
            return;
        }
        if (cmd == "set_tray_mode") {
            close_to_tray_ = req.boolean("close_to_tray", true);
            save_app_settings();
            reply(true, "{\"close_to_tray\":" + std::string(close_to_tray_ ? "true" : "false") + "}");
            return;
        }
        if (cmd == "set_autostart") {
            bool en = req.boolean("autostart", false);
            bool ok = set_autostart_enabled(en);
            bool cur = get_autostart_enabled();
            reply(ok, "{\"autostart\":" + std::string(cur ? "true" : "false") + "}");
            return;
        }
        if (cmd == "save_app_settings") {
            if (req.has("close_to_tray")) close_to_tray_ = req.boolean("close_to_tray", true);
            if (req.has("lang"))  pref_lang_  = req.str("lang", "zh-CN");
            if (req.has("theme")) pref_theme_ = req.str("theme", "mint");
            save_app_settings();
            reply(true, "{}");
            return;
        }
        if (cmd == "get_app_settings") {
            bool autostart = get_autostart_enabled();
            reply(true, "{\"close_to_tray\":" + std::string(close_to_tray_ ? "true" : "false") +
                        ",\"autostart\":" + std::string(autostart ? "true" : "false") +
                        ",\"lang\":" + jmini::esc(pref_lang_) +
                        ",\"theme\":" + jmini::esc(pref_theme_) +
                        ",\"pc_name\":" + jmini::esc(pc_name_) +
                        ",\"version\":\"2.2.1\",\"maximized\":" +
                        std::string(IsZoomed(hwnd_) ? "true" : "false") + "}");
            return;
        }

        if (cmd == "list_devices") {
            auto devs = S31UsbLink::enumerate_devices();
            if (!usb_.is_open() && !devs.empty() && !flashing_) {
                if (usb_.open(devs[0].path, 600)) {
                    cur_display_name_ = wide_to_utf8(devs[0].display_name);
                }
            } else if (usb_.is_open()) {
                for (const auto &d : devs) {
                    if (d.path == usb_.current_path()) {
                        cur_display_name_ = wide_to_utf8(d.display_name);
                        break;
                    }
                }
            }
            std::string base = exe_dir_utf8();
            /* Resolve default TX/RX build bins relative to esp32s31_host_app */
            std::string parent = base;
            size_t sl = parent.find_last_of("\\/");
            if (sl != std::string::npos) parent.resize(sl);
            std::string tx_bin = parent + "\\esp32s31_a2dp_ble_tx\\build-esp32s31\\esp32s31_a2dp_ble_tx.bin";
            std::string rx_bin = parent + "\\esp32s31_a2dp_ble_rx\\build-esp32s31\\esp32s31_a2dp_ble_rx.bin";

            std::ostringstream o;
            o << "{\"current_path\":" << jmini::esc(wide_to_utf8(usb_.current_path()))
              << ",\"current_pid\":" << usb_.current_pid()
              << ",\"current_name\":" << jmini::esc(cur_display_name_)
              << ",\"pc_name\":" << jmini::esc(pc_name_)
              << ",\"tx_bin\":" << jmini::esc(tx_bin)
              << ",\"rx_bin\":" << jmini::esc(rx_bin)
              << ",\"devices\":[";
            for (size_t i = 0; i < devs.size(); i++) {
                if (i) o << ",";
                o << "{\"path\":" << jmini::esc(wide_to_utf8(devs[i].path))
                  << ",\"vid\":" << devs[i].vid
                  << ",\"pid\":" << devs[i].pid
                  << ",\"mode\":" << jmini::esc(mode_from_pid(devs[i].pid))
                  << ",\"product_name\":" << jmini::esc(wide_to_utf8(devs[i].product_name))
                  << ",\"display_name\":" << jmini::esc(wide_to_utf8(devs[i].display_name))
                  << ",\"label\":" << jmini::esc(wide_to_utf8(devs[i].label)) << "}";
            }
            o << "]}";
            reply(true, o.str());
            return;
        }

        if (cmd == "select_device") {
            std::wstring p = utf8_to_wide(req.str("path", ""));
            bool ok = !p.empty() && usb_.open(p, 600);
            if (ok) {
                cur_display_name_ = wide_to_utf8(usb_.current_product_name());
                auto devs = S31UsbLink::enumerate_devices();
                for (const auto &d : devs) {
                    if (d.path == p) { cur_display_name_ = wide_to_utf8(d.display_name); break; }
                }
            }
            std::ostringstream o;
            o << "{\"pid\":" << usb_.current_pid()
              << ",\"name\":" << jmini::esc(cur_display_name_)
              << ",\"mode\":" << jmini::esc(mode_from_pid(usb_.current_pid())) << "}";
            reply(ok, o.str());
            return;
        }

        if (cmd == "tray_probe_battery") {
            /* Lightweight on-hover refresh when minimized to tray */
            if (!flashing_) {
                auto devs = S31UsbLink::enumerate_devices();
                for (const auto &d : devs) {
                    if (mode_from_pid(d.pid) == "tx") {
                        S31UsbLink tmp;
                        if (tmp.open(d.path, 350)) {
                            s31_ctrl_ble_status_t bl{};
                            s31_ctrl_bt_status_t bt{};
                            bool got_ble = tmp.get_ble_status(bl);
                            bool got_bt  = tmp.get_bt_status(bt);
                            if (got_ble && bl.connected) {
                                update_tray_tooltip_async(bl.peer_name, bl.peer_battery_pct);
                            } else if (got_bt && bt.link_state >= 2) {
                                update_tray_tooltip_async(bt.peer_name, bt.peer_battery_pct);
                            } else {
                                update_tray_tooltip_async("", 0xFFu);
                            }
                        }
                        break;
                    }
                }
            }
            return;
        }

        if (cmd == "pick_bin_file") {
            wchar_t file[MAX_PATH] = {0};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner   = hwnd_;
            ofn.lpstrFilter = L"ESP32-S31 Firmware (*.bin)\0*.bin\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile   = file;
            ofn.nMaxFile    = MAX_PATH;
            ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                reply(true, "{\"path\":" + jmini::esc(wide_to_utf8(file)) + "}");
            } else {
                reply(false, "{}");
            }
            return;
        }

        if (cmd == "save_json_file") {
            wchar_t file[MAX_PATH] = L"dsp_rack_preset.json";
            std::wstring def = utf8_to_wide(req.str("name", "dsp_rack_preset.json"));
            wcsncpy(file, def.c_str(), MAX_PATH - 1);
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner   = hwnd_;
            ofn.lpstrFilter = L"DSP Preset JSON (*.json)\0*.json\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile   = file;
            ofn.nMaxFile    = MAX_PATH;
            ofn.lpstrDefExt = L"json";
            ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn)) {
                std::string content = req.str("content", "{}");
                HANDLE hf = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hf != INVALID_HANDLE_VALUE) {
                    DWORD w = 0;
                    WriteFile(hf, content.data(), (DWORD)content.size(), &w, nullptr);
                    CloseHandle(hf);
                    reply(true, "{\"path\":" + jmini::esc(wide_to_utf8(file)) + "}");
                    return;
                }
            }
            reply(false, "{}");
            return;
        }

        if (cmd == "open_json_file") {
            wchar_t file[MAX_PATH] = {0};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner   = hwnd_;
            ofn.lpstrFilter = L"DSP Preset / AutoEQ (*.json;*.txt)\0*.json;*.txt\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile   = file;
            ofn.nMaxFile    = MAX_PATH;
            ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                HANDLE hf = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                if (hf != INVALID_HANDLE_VALUE) {
                    DWORD sz = GetFileSize(hf, nullptr);
                    if (sz > 0 && sz < 512 * 1024) {
                        std::string buf(sz, '\0');
                        DWORD rd = 0;
                        ReadFile(hf, buf.data(), sz, &rd, nullptr);
                        CloseHandle(hf);
                        reply(true, "{\"path\":" + jmini::esc(wide_to_utf8(file)) + ",\"content\":" + jmini::esc(buf) + "}");
                        return;
                    }
                    CloseHandle(hf);
                }
            }
            reply(false, "{}");
            return;
        }

        if (cmd == "flash_bin") {
            std::wstring bin = utf8_to_wide(req.str("path", ""));
            uint8_t slot = (uint8_t)req.i64("slot", 0);
            bool auto_iap = req.boolean("auto_iap", true);
            if (bin.empty()) { reply(false, "{\"err\":\"请选择 .bin 固件文件\"}"); return; }
            flashing_ = true;
            reply(true, "{\"started\":true}");
            std::thread([this, bin, slot, auto_iap]() {
                auto send_prog = [this](int pct, const std::string &msg, bool done, bool ok) {
                    std::ostringstream o;
                    o << "{\"event\":\"flash_progress\",\"pct\":" << pct
                      << ",\"msg\":" << jmini::esc(msg)
                      << ",\"done\":" << (done ? "true" : "false")
                      << ",\"ok\":" << (ok ? "true" : "false") << "}";
                    post_js_async(o.str());
                };
                if (auto_iap && usb_.is_open() && usb_.current_pid() != 0x31B0u) {
                    send_prog(1, "正在重启设备进入 IAP Bootloader (PID 0x31B0)...", false, true);
                    usb_.reboot_to_iap();
                    usb_.close();
                    Sleep(2200);
                } else {
                    usb_.close();
                }
                std::wstring err;
                bool ok = S31UsbLink::flash_firmware_bin(
                    bin, slot, true, true,
                    [&](int pct, const std::wstring &m) { send_prog(pct, wide_to_utf8(m), false, true); },
                    err);
                if (ok) {
                    send_prog(100, "固件刷写与校验成功！正在等待设备重连...", true, true);
                } else {
                    send_prog(0, "升级失败: " + wide_to_utf8(err), true, false);
                }
                flashing_ = false;
            }).detach();
            return;
        }

        /* ---- Device-connected WinUSB commands ---- */
        if (!ensure_open()) {
            reply(false, "{\"disconnected\":true}");
            return;
        }

        if (cmd == "poll_state") {
            s31_iap_info_t info{};
            if (!usb_.get_info(info)) {
                usb_.close();
                reply(false, "{\"disconnected\":true}");
                return;
            }
            uint16_t pid = usb_.current_pid();
            std::string mode = mode_from_pid(pid);
            if (cur_display_name_.empty()) {
                cur_display_name_ = wide_to_utf8(usb_.current_product_name());
            }
            std::ostringstream o;
            o << "{\"vid\":" << usb_.current_vid() << ",\"pid\":" << pid << ",\"mode\":" << jmini::esc(mode)
              << ",\"dev_name\":" << jmini::esc(cur_display_name_)
              << ",\"info\":{\"app_name\":" << jmini::esc(info.app_name)
              << ",\"app_ver\":" << jmini::esc(info.app_ver)
              << ",\"slot\":" << (int)info.running_slot
              << ",\"run_mode\":" << (int)info.run_mode
              << ",\"flash_mb\":" << (info.flash_size / (1024u * 1024u))
              << ",\"psram_mb\":" << (info.psram_size / (1024u * 1024u)) << "}";

            if (mode == "tx" || mode == "rx") {
                s31_ctrl_sys_telem_t t{};
                if (usb_.get_sys_telem(t)) {
                    o << ",\"telem\":{"
                      << "\"core0\":" << jmini::f_str(t.core0_pct_x10 * 0.1f)
                      << ",\"core1\":" << jmini::f_str(t.core1_pct_x10 * 0.1f)
                      << ",\"total\":" << jmini::f_str(t.total_pct_x10 * 0.1f)
                      << ",\"temp_c\":" << jmini::f_str(t.die_temp_x10 * 0.1f)
                      << ",\"cpu_mhz\":" << t.cpu_mhz
                      << ",\"aac_vbr\":" << (t.aac_vbr ? "true" : "false")
                      << ",\"aac_force\":" << (t.aac_force ? "true" : "false")
                      << ",\"aac_bps\":" << t.aac_pref_bitrate
                      << ",\"sbc_bitpool\":" << (int)t.sbc_bitpool
                      << ",\"sbc_dual\":" << (t.sbc_dual_ch ? "true" : "false")
                      << ",\"lhdc_q\":" << (int)t.lhdc_quality
                      << ",\"dsp_active\":" << (t.dsp_active ? "true" : "false")
                      << ",\"enc_avg_us\":" << t.enc_avg_us
                      << ",\"enc_max_us\":" << t.enc_max_us
                      << ",\"frame_budget_us\":" << t.frame_budget_us
                      << ",\"dsp_avg_us\":" << t.dsp_avg_us
                      << ",\"dsp_max_us\":" << t.dsp_max_us
                      << ",\"dsp_rate_hz\":" << t.dsp_rate_hz
                      << ",\"peak_in_l\":" << jmini::f_str(t.peak_in_l_x10 * 0.1f)
                      << ",\"peak_in_r\":" << jmini::f_str(t.peak_in_r_x10 * 0.1f)
                      << ",\"peak_out_l\":" << jmini::f_str(t.peak_out_l_x10 * 0.1f)
                      << ",\"peak_out_r\":" << jmini::f_str(t.peak_out_r_x10 * 0.1f)
                      << ",\"lim_gr\":" << jmini::f_str(t.lim_gr_x10 * 0.1f)
                      << ",\"comp_gr\":" << jmini::f_str(t.comp_gr_x10 * 0.1f)
                      << ",\"free_heap\":" << t.free_internal_b
                      << ",\"free_psram\":" << t.free_psram_b
                      << ",\"pkts_ok\":" << t.tx_pkts_ok
                      << ",\"drops\":" << t.tx_drops
                      << ",\"ring_used\":" << t.ring_used_b
                      << ",\"ring_cap\":" << t.ring_cap_b << "}";
                }
            }
            if (mode == "tx") {
                std::string tray_peer;
                uint8_t tray_batt = 0xFFu;
                s31_ctrl_bt_status_t bt{};
                if (usb_.get_bt_status(bt)) {
                    if (bt.link_state >= 2) {
                        tray_peer = bt.peer_name;
                        tray_batt = bt.peer_battery_pct;
                    }
                    o << ",\"bt\":{"
                      << "\"link_state\":" << (int)bt.link_state
                      << ",\"media_state\":" << (int)bt.media_state
                      << ",\"codec\":" << (int)bt.active_codec
                      << ",\"ldac_eqmid\":" << (int)bt.ldac_eqmid
                      << ",\"scanning\":" << (bt.scanning ? "true" : "false")
                      << ",\"avrc_conn\":" << (bt.avrc_connected ? "true" : "false")
                      << ",\"avrc_abs\":" << (bt.avrc_abs_vol ? "true" : "false")
                      << ",\"avrc_vol\":" << (int)bt.avrc_vol
                      << ",\"battery\":" << (int)bt.peer_battery_pct
                      << ",\"usb_play_active\":" << (bt.usb_play_active ? "true" : "false")
                      << ",\"usb_play_rate\":" << bt.usb_play_rate_hz
                      << ",\"bt_rate\":" << bt.bt_rate_hz
                      << ",\"bt_bitrate\":" << bt.bt_bitrate_bps
                      << ",\"mtu\":" << bt.audio_mtu
                      << ",\"peer_cod\":" << bt.peer_cod
                      << ",\"peer_cat\":" << jmini::esc(cod_category_zh(bt.peer_cod))
                      << ",\"peer_bda\":" << jmini::esc(fmt_bda(bt.peer_bda))
                      << ",\"peer_name\":" << jmini::esc(bt.peer_name) << "}";
                }
                s31_ctrl_ble_status_t bl{};
                if (usb_.get_ble_status(bl)) {
                    if (bl.connected) {
                        tray_peer = bl.peer_name;
                        tray_batt = bl.peer_battery_pct;
                    }
                    o << ",\"ble\":{"
                      << "\"state\":" << (int)bl.state
                      << ",\"scanning\":" << (bl.scanning ? "true" : "false")
                      << ",\"connected\":" << (bl.connected ? "true" : "false")
                      << ",\"tws_stereo\":" << (bl.tws_stereo ? "true" : "false")
                      << ",\"peer2_conn\":" << (bl.peer2_connected ? "true" : "false")
                      << ",\"cis_cnt\":" << (int)bl.active_cis_count
                      << ",\"pref_codec\":" << (int)bl.pref_codec
                      << ",\"active_codec\":" << (int)bl.active_codec
                      << ",\"active_rate\":" << bl.active_rate_hz
                      << ",\"active_frame_us\":" << bl.active_frame_us
                      << ",\"active_bitrate\":" << bl.active_bitrate_bps
                      << ",\"vcp_active\":" << (bl.vcp_active ? "true" : "false")
                      << ",\"vcp_vol\":" << (int)bl.vcp_vol
                      << ",\"vcp_mute\":" << (bl.vcp_mute ? "true" : "false")
                      << ",\"battery\":" << (int)bl.peer_battery_pct
                      << ",\"peer_name\":" << jmini::esc(bl.peer_name)
                      << ",\"peer2_name\":" << jmini::esc(bl.peer2_name)
                      << ",\"peer_bda\":" << jmini::esc(fmt_bda(bl.peer_addr_msb)) << "}";
                }
                update_tray_tooltip_async(tray_peer, tray_batt);
                if (req.boolean("with_lists", false)) {
                    std::vector<s31_ctrl_mem_entry_t> mems;
                    if (usb_.get_bt_mem_list(mems)) {
                        o << ",\"mem\":[";
                        for (size_t i = 0; i < mems.size(); i++) {
                            if (i) o << ",";
                            o << "{\"bda\":" << jmini::esc(fmt_bda(mems[i].bda))
                              << ",\"name\":" << jmini::esc(mems[i].name)
                              << ",\"cat\":" << jmini::esc(cod_category_zh(mems[i].cod))
                              << ",\"pref_codec\":" << (int)mems[i].pref_codec
                              << ",\"pref_rate\":" << mems[i].pref_rate_hz << "}";
                        }
                        o << "]";
                    }
                    std::vector<s31_ctrl_scan_entry_t> scans;
                    if (usb_.get_bt_scan_list(scans)) {
                        o << ",\"bt_scan\":[";
                        for (size_t i = 0; i < scans.size(); i++) {
                            if (i) o << ",";
                            o << "{\"idx\":" << i
                              << ",\"bda\":" << jmini::esc(fmt_bda(scans[i].bda))
                              << ",\"rssi\":" << (int)scans[i].rssi
                              << ",\"is_audio\":" << (scans[i].is_audio ? "true" : "false")
                              << ",\"cat\":" << jmini::esc(cod_category_zh(scans[i].cod))
                              << ",\"name\":" << jmini::esc(scans[i].name) << "}";
                        }
                        o << "]";
                    }
                    std::vector<s31_ctrl_ble_scan_entry_t> bscans;
                    if (usb_.get_ble_scan_list(bscans)) {
                        o << ",\"ble_scan\":[";
                        for (size_t i = 0; i < bscans.size(); i++) {
                            if (i) o << ",";
                            o << "{\"idx\":" << i
                              << ",\"bda\":" << jmini::esc(fmt_bda(bscans[i].addr_msb))
                              << ",\"rssi\":" << (int)bscans[i].rssi
                              << ",\"has_ascs\":" << (bscans[i].has_ascs ? "true" : "false")
                              << ",\"has_rsi\":" << (bscans[i].has_rsi ? "true" : "false")
                              << ",\"name\":" << jmini::esc(bscans[i].name) << "}";
                        }
                        o << "]";
                    }
                }
            } else if (mode == "rx") {
                s31_ctrl_rx_status_t rx{};
                if (usb_.get_rx_status(rx)) {
                    o << ",\"rx\":{"
                      << "\"classic_conn\":" << (rx.classic_connected ? "true" : "false")
                      << ",\"classic_stream\":" << (rx.classic_streaming ? "true" : "false")
                      << ",\"classic_codec\":" << (int)rx.classic_codec
                      << ",\"discoverable\":" << (rx.discoverable ? "true" : "false")
                      << ",\"auto_reconnect\":" << (rx.auto_reconnect ? "true" : "false")
                      << ",\"vol_dsp_mode\":" << (rx.vol_dsp_mode ? "true" : "false")
                      << ",\"avrc_vol\":" << (int)rx.avrc_vol
                      << ",\"ble_conn\":" << (rx.ble_connected ? "true" : "false")
                      << ",\"ble_stream\":" << (rx.ble_streaming ? "true" : "false")
                      << ",\"ble_lc3plus\":" << (rx.ble_is_lc3plus ? "true" : "false")
                      << ",\"ble_cis\":" << (int)rx.ble_cis_count
                      << ",\"usb_cap_active\":" << (rx.usb_cap_active ? "true" : "false")
                      << ",\"bt_rate\":" << rx.bt_rate_hz
                      << ",\"usb_cap_rate\":" << rx.usb_cap_rate_hz
                      << ",\"ble_rate\":" << rx.ble_rate_hz
                      << ",\"ble_frame_us\":" << rx.ble_frame_us
                      << ",\"asrc_ppm\":" << rx.asrc_trim_ppm
                      << ",\"rx_frames\":" << rx.rx_frames_lo
                      << ",\"rx_errors\":" << rx.rx_errors
                      << ",\"peer_bda\":" << jmini::esc(fmt_bda(rx.peer_bda))
                      << ",\"own_bda\":" << jmini::esc(fmt_bda(rx.own_bda))
                      << ",\"peer_name\":" << jmini::esc(rx.peer_name) << "}";
                }
            }
            o << "}";
            reply(true, o.str());
            return;
        }

        if (cmd == "dspv2_get") {
            s31_dspv2_cfg_t cfg{};
            if (usb_.get_dspv2_config(cfg)) {
                reply(true, dspv2_to_json(cfg));
            } else {
                reply(false, "{}");
            }
            return;
        }

        if (cmd == "dspv2_set") {
            s31_dspv2_cfg_t cfg{};
            if (!json_to_dspv2(req.get("cfg"), cfg)) {
                reply(false, "{\"err\":\"bad_json\"}");
                return;
            }
            bool ok = usb_.set_dspv2_config(cfg);
            reply(ok, "{}");
            return;
        }

        if (cmd == "dspv2_save") {
            uint32_t act = (uint32_t)req.i64("action", 0);
            bool ok = usb_.save_dspv2(act);
            s31_dspv2_cfg_t cfg{};
            if (ok && usb_.get_dspv2_config(cfg)) {
                reply(true, dspv2_to_json(cfg));
            } else {
                reply(ok, "{}");
            }
            return;
        }

        if (cmd == "bt_scan") {
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_SCAN, (uint32_t)req.i64("sec", 8), 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_connect") {
            uint32_t st = 1;
            bool ok = false;
            std::string bda_s = req.str("bda", "");
            if (!bda_s.empty()) {
                uint8_t bda[6];
                if (parse_bda(bda_s, bda)) {
                    ok = usb_.xfer(S31_OP_BT_CONNECT, 0, 0, bda, 6, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
                }
            } else {
                ok = usb_.xfer(S31_OP_BT_CONNECT, (uint32_t)req.i64("idx", 0), 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            }
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_disconnect") {
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_DISCONNECT, 0, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_forget") {
            uint32_t st = 1;
            bool ok = false;
            std::string bda_s = req.str("bda", "");
            if (bda_s == "all") {
                ok = usb_.xfer(S31_OP_BT_FORGET, 0xFFFFFFFFu, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            } else {
                uint8_t bda[6];
                if (parse_bda(bda_s, bda)) {
                    ok = usb_.xfer(S31_OP_BT_FORGET, 0, 0, bda, 6, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
                }
            }
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_set_codec") {
            uint32_t codec = (uint32_t)req.i64("codec", 0);
            uint32_t eqmid = (uint32_t)req.i64("eqmid", 0);
            uint32_t rate  = (uint32_t)req.i64("rate", 0);
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_SET_CODEC, (codec & 0xFFu) | ((eqmid & 0xFFu) << 8), rate,
                                nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_set_aac") {
            uint32_t bps = (uint32_t)req.i64("bps", 256000);
            uint32_t flags = (req.boolean("vbr", false) ? 1u : 0u) | (req.boolean("force", false) ? 2u : 0u);
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_SET_AAC, bps, flags, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_set_sbc") {
            uint32_t bp = (uint32_t)req.i64("bitpool", 53);
            uint32_t dual = req.boolean("dual", false) ? 1u : 0u;
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_SET_SBC, (bp & 0xFFu) | (dual << 8), 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_set_lhdc") {
            uint32_t q = (uint32_t)req.i64("quality", 7);
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_SET_LHDC, q, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_set_vol") {
            uint32_t vol = (uint32_t)req.i64("vol", 64);
            uint32_t sync = req.boolean("sync", true) ? 1u : 0u;
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_SET_VOL, vol, sync, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "bt_hid") {
            uint32_t usage = (uint32_t)req.i64("usage", 0);
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BT_HID_KEY, usage, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "ble_scan") {
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BLE_SCAN, (uint32_t)req.i64("sec", 8), 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "ble_connect") {
            uint32_t idx0 = (uint32_t)req.i64("idx0", 0);
            uint32_t idx1 = (uint32_t)req.i64("idx1", 0xFFFF);
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BLE_CONNECT, idx0, idx1, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "ble_disconnect") {
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BLE_DISCONNECT, 0, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "ble_set_codec") {
            uint32_t codec = (uint32_t)req.i64("codec", 0);
            uint32_t dcode = (uint32_t)req.i64("dur_code", 0);
            uint32_t kbps  = (uint32_t)req.i64("kbps", 192);
            uint32_t rate  = (uint32_t)req.i64("rate", 48000);
            uint32_t st = 1;
            uint32_t a0 = (codec & 0xFFu) | ((dcode & 0xFFu) << 8) | ((kbps & 0xFFFFu) << 16);
            bool ok = usb_.xfer(S31_OP_BLE_SET_CODEC, a0, rate, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "ble_set_vol") {
            uint32_t vol = (uint32_t)req.i64("vol", 128);
            uint32_t mute = req.boolean("mute", false) ? 1u : 0u;
            uint32_t st = 1;
            bool ok = usb_.xfer(S31_OP_BLE_SET_VOL, vol, mute, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
            reply(ok, "{}");
            return;
        }

        if (cmd == "rx_ctrl") {
            bool ok = usb_.rx_ctrl((uint32_t)req.i64("action", 0), (uint32_t)req.i64("val", 0));
            reply(ok, "{}");
            return;
        }

        if (cmd == "cli_exec") {
            std::string out;
            bool ok = usb_.exec_cli(req.str("text", ""), &out);
            reply(ok, "{\"out\":" + jmini::esc(out) + "}");
            return;
        }

        if (cmd == "bt_switch_le_audio") {
            bool enable_le = req.boolean("enable", true);
            std::string out;
            bool ok = usb_.exec_cli(enable_le ? "codec lc3" : "codec auto", &out);
            reply(ok, "{\"out\":" + jmini::esc(out) + "}");
            return;
        }

        if (cmd == "enter_iap") {
            bool ok = usb_.reboot_to_iap();
            if (ok) usb_.close();
            reply(ok, "{}");
            return;
        }

        reply(false, "{\"err\":\"unknown_cmd\"}");
    }

    static LRESULT CALLBACK s_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        StudioApp *self = nullptr;
        if (msg == WM_NCCREATE) {
            auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
            self = static_cast<StudioApp *>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<StudioApp *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->wnd_proc(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_NCCALCSIZE:
                if (wp == TRUE) {
                    /* Maximized bounds are already clamped to rcWork in WM_GETMINMAXINFO;
                     * return 0 cleanly so we never cover the Windows Taskbar or clip edges. */
                    return 0;
                }
                break;

            case WM_NCHITTEST: {
                POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                RECT rc{};
                GetWindowRect(hwnd, &rc);
                const int b = 6;
                if (!IsZoomed(hwnd)) {
                    bool l = pt.x < rc.left + b;
                    bool r = pt.x >= rc.right - b;
                    bool t = pt.y < rc.top + b;
                    bool bt = pt.y >= rc.bottom - b;
                    if (t && l) return HTTOPLEFT;
                    if (t && r) return HTTOPRIGHT;
                    if (bt && l) return HTBOTTOMLEFT;
                    if (bt && r) return HTBOTTOMRIGHT;
                    if (l) return HTLEFT;
                    if (r) return HTRIGHT;
                    if (t) return HTTOP;
                    if (bt) return HTBOTTOM;
                }
                return HTCLIENT;
            }

            case WM_SIZE:
                resize_webview();
                if (wv_) {
                    std::string ev = std::string("{\"event\":\"win_state\",\"maximized\":") +
                                     (IsZoomed(hwnd) ? "true" : "false") + "}";
                    std::wstring ws = utf8_to_wide(ev);
                    wv_->PostWebMessageAsJson(ws.c_str());
                }
                return 0;

            case WM_GETMINMAXINFO: {
                auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);
                mmi->ptMinTrackSize.x = 860;
                mmi->ptMinTrackSize.y = 600;
                HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(hMon, &mi)) {
                    mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                    mmi->ptMaxPosition.y = mi.rcWork.top  - mi.rcMonitor.top;
                    mmi->ptMaxSize.x     = mi.rcWork.right  - mi.rcWork.left;
                    mmi->ptMaxSize.y     = mi.rcWork.bottom - mi.rcWork.top;
                }
                return 0;
            }

            case WM_CLOSE:
                if (close_to_tray_) {
                    minimize_to_tray();
                } else {
                    destroy_webview();
                    remove_tray();
                    DestroyWindow(hwnd);
                }
                return 0;

            case WM_APP_WINCTL:
                if (wp == 1) {
                    ReleaseCapture();
                    SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                } else if (wp == 2) {
                    ShowWindow(hwnd, SW_MINIMIZE);
                } else if (wp == 3) {
                    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                } else if (wp == 4) {
                    minimize_to_tray();
                } else if (wp == 5) {
                    destroy_webview();
                    remove_tray();
                    DestroyWindow(hwnd);
                } else if (wp == 10 && lp >= 1 && lp <= 8) {
                    ReleaseCapture();
                    SendMessageW(hwnd, WM_SYSCOMMAND, SC_SIZE | (WPARAM)lp, 0);
                }
                return 0;

            case WM_APP_WAKE:
                restore_from_tray();
                return 0;

            case WM_APP_POST_JS: {
                auto *s = reinterpret_cast<std::string *>(lp);
                if (s) {
                    if (wv_) {
                        std::wstring ws = utf8_to_wide(*s);
                        wv_->PostWebMessageAsJson(ws.c_str());
                    }
                    delete s;
                }
                return 0;
            }

            case WM_APP_TRAYTIP: {
                auto *ws = reinterpret_cast<std::wstring *>(lp);
                if (ws) {
                    if (tray_added_) {
                        wcsncpy(nid_.szTip, ws->c_str(), 127);
                        nid_.szTip[127] = L'\0';
                        NOTIFYICONDATAW mod = nid_;
                        mod.uFlags = NIF_TIP;
                        Shell_NotifyIconW(NIM_MODIFY, &mod);
                    }
                    delete ws;
                }
                return 0;
            }

            case WM_APP_TRAY:
                if (lp == WM_MOUSEMOVE && !IsWindowVisible(hwnd)) {
                    ULONGLONG now = GetTickCount64();
                    if (now - last_tray_probe_ms_ > 10000ULL) {
                        last_tray_probe_ms_ = now;
                        enqueue_request("{\"id\":0,\"cmd\":\"tray_probe_battery\"}");
                    }
                } else if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
                    restore_from_tray();
                } else if (lp == WM_RBUTTONUP) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"打开 ESP32-S31 控制面板");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"完全退出");
                    SetForegroundWindow(hwnd);
                    TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
                    DestroyMenu(menu);
                }
                return 0;

            case WM_COMMAND:
                if (LOWORD(wp) == ID_TRAY_OPEN) {
                    restore_from_tray();
                    return 0;
                } else if (LOWORD(wp) == ID_TRAY_EXIT) {
                    destroy_webview();
                    remove_tray();
                    DestroyWindow(hwnd);
                    return 0;
                }
                break;

            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    bool start_minimized = false;
    if (lpCmdLine && (wcsstr(lpCmdLine, L"--minimized") != nullptr || wcsstr(lpCmdLine, L"-m") != nullptr)) {
        start_minimized = true;
    }

    HANDLE hMtx = CreateMutexW(nullptr, FALSE, L"Local\\ESP32S31_Audio_Studio_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!start_minimized) {
            if (HWND prev = FindWindowW(kWndClass, nullptr)) {
                PostMessageW(prev, WM_APP_WAKE, 0, 0);
            }
        }
        if (hMtx) CloseHandle(hMtx);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    StudioApp app;
    int rc = 1;
    if (app.init(hInst, start_minimized)) {
        rc = app.run();
    }
    CoUninitialize();
    if (hMtx) CloseHandle(hMtx);
    return rc;
}
