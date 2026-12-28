#include "s31_usb_link.h"
#include <setupapi.h>
#include <cwctype>
#include <cstring>
#include <cstdio>
#include <algorithm>

static const GUID GUID_S31_WINUSB = {
    0x7e2a91b4, 0x4f62, 0x4c31, {0xa8, 0xd5, 0xe3, 0x1b, 0x00, 0x00, 0x00, 0x01}
};

static constexpr uint8_t S31_EP_OUT = 0x01u;
static constexpr uint8_t S31_EP_IN  = 0x81u;

static uint16_t parse_hex_tag(const std::wstring &lower, const wchar_t *tag) {
    size_t p = lower.find(tag);
    if (p == std::wstring::npos) return 0;
    p += wcslen(tag);
    if (p + 4 > lower.size()) return 0;
    return (uint16_t)wcstoul(lower.substr(p, 4).c_str(), nullptr, 16);
}

static uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void calc_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };
    uint64_t total_bits = (uint64_t)len * 8ULL;
    size_t padded = ((len + 9u + 63u) / 64u) * 64u;
    std::vector<uint8_t> buf(padded, 0);
    if (len) memcpy(buf.data(), data, len);
    buf[len] = 0x80u;
    for (int i = 0; i < 8; i++) buf[padded - 1 - i] = (uint8_t)(total_bits >> (i * 8));

    for (size_t off = 0; off < padded; off += 64u) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            const uint8_t *p = buf.data() + off + i * 4;
            w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
        }
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4], f=h[5], g=h[6], hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    for (int i = 0; i < 8; i++) {
        out[i*4+0] = (uint8_t)(h[i] >> 24);
        out[i*4+1] = (uint8_t)(h[i] >> 16);
        out[i*4+2] = (uint8_t)(h[i] >> 8);
        out[i*4+3] = (uint8_t)(h[i]);
    }
}

const char *S31UsbLink::status_name(uint32_t st) {
    static const char *const k[] = {
        "OK", "BAD_REQUEST", "RANGE", "STATE", "FLASH", "CRC", "INVALID_IMAGE",
        "NO_SLOT", "PROTECTED", "LOADER_ONLY", "NO_SD", "IO_ERROR", "BUSY", "UNSUPPORTED"
    };
    return (st < sizeof(k) / sizeof(k[0])) ? k[st] : "ERR";
}

static bool is_supported_vid_pid(uint16_t vid, uint16_t pid) {
    /* Espressif unified VID 0x303A: TX=0x7001, RX=0x7002 (and future 0x7000..0x70FF range) */
    if (vid == 0x303Au && pid >= 0x7000u && pid <= 0x70FFu) return true;
    /* Legacy PIDs & Factory IAP Bootloader (kept at 0x1209:0x31B0) */
    if (vid == 0x1209u && (pid == 0x31B0u || pid == 0x31B4u || pid == 0x31B6u)) return true;
    return false;
}

static std::wstring read_usb_product_string_from_handle(WINUSB_INTERFACE_HANDLE hu) {
    if (!hu) return {};
    USB_DEVICE_DESCRIPTOR dd{};
    ULONG got = 0;
    if (!WinUsb_GetDescriptor(hu, USB_DEVICE_DESCRIPTOR_TYPE, 0, 0,
                              reinterpret_cast<PUCHAR>(&dd), sizeof(dd), &got) ||
        got < sizeof(dd) || dd.iProduct == 0) {
        return {};
    }
    uint8_t sbuf[256] = {0};
    got = 0;
    if (!WinUsb_GetDescriptor(hu, USB_STRING_DESCRIPTOR_TYPE, dd.iProduct, 0x0409,
                              sbuf, sizeof(sbuf), &got) || got < 4) {
        return {};
    }
    uint8_t bLen = sbuf[0];
    if (bLen > got) bLen = (uint8_t)got;
    size_t nchars = (bLen >= 2) ? ((bLen - 2u) / 2u) : 0u;
    std::wstring out;
    out.reserve(nchars);
    for (size_t i = 0; i < nchars; i++) {
        wchar_t ch = (wchar_t)(sbuf[2 + i * 2] | (sbuf[3 + i * 2] << 8));
        if (ch == L'\0') break;
        out.push_back(ch);
    }
    return out;
}

static std::wstring probe_usb_product_string(const std::wstring &path) {
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return {};
    WINUSB_INTERFACE_HANDLE hu = nullptr;
    std::wstring prod;
    if (WinUsb_Initialize(hf, &hu)) {
        prod = read_usb_product_string_from_handle(hu);
        WinUsb_Free(hu);
    }
    CloseHandle(hf);
    return prod;
}

static std::wstring fallback_name_for_pid(uint16_t vid, uint16_t pid) {
    if (pid == 0x7001u || pid == 0x31B4u) return L"ESP32S31 USB Dongle TX";
    if (pid == 0x7002u || pid == 0x31B6u) return L"ESP32S31 USB Dongle RX";
    if (pid == 0x31B0u)                   return L"ESP32S31 IAP Bootloader";
    wchar_t buf[64];
    swprintf(buf, 64, L"ESP32-S31 Device (0x%04X:0x%04X)", vid, pid);
    return buf;
}

std::vector<S31DeviceEntry> S31UsbLink::enumerate_devices() {
    std::vector<S31DeviceEntry> list;
    HDEVINFO hi = SetupDiGetClassDevsW(&GUID_S31_WINUSB, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hi == INVALID_HANDLE_VALUE) return list;

    SP_DEVICE_INTERFACE_DATA did{};
    did.cbSize = sizeof(did);
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(hi, nullptr, &GUID_S31_WINUSB, idx, &did); idx++) {
        DWORD req = 0;
        SetupDiGetDeviceInterfaceDetailW(hi, &did, nullptr, 0, &req, nullptr);
        if (req <= sizeof(DWORD)) continue;
        std::vector<uint8_t> mem(req, 0);
        auto *det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(mem.data());
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(hi, &did, det, req, nullptr, nullptr)) {
            S31DeviceEntry e;
            e.path = det->DevicePath;
            std::wstring low = e.path;
            for (auto &ch : low) ch = (wchar_t)towlower(ch);
            e.vid = parse_hex_tag(low, L"vid_");
            e.pid = parse_hex_tag(low, L"pid_");
            if (!is_supported_vid_pid(e.vid, e.pid)) continue;
            e.product_name = probe_usb_product_string(e.path);
            if (e.product_name.empty()) e.product_name = fallback_name_for_pid(e.vid, e.pid);
            list.push_back(std::move(e));
        }
    }
    SetupDiDestroyDeviceInfoList(hi);
    /* Prefer TX first, then IAP, then RX */
    std::sort(list.begin(), list.end(), [](const S31DeviceEntry &a, const S31DeviceEntry &b) {
        auto rank = [](uint16_t pid) {
            if (pid == 0x7001u || pid == 0x31B4u) return 0;
            if (pid == 0x31B0u) return 1;
            if (pid == 0x7002u || pid == 0x31B6u) return 2;
            return 3;
        };
        if (rank(a.pid) != rank(b.pid)) return rank(a.pid) < rank(b.pid);
        return a.path < b.path;
    });
    /* Deduplicate identical product names with " #1", " #2" suffix when >1 identical device is attached */
    for (size_t i = 0; i < list.size(); i++) {
        size_t total_same = 0, my_idx = 0;
        for (size_t j = 0; j < list.size(); j++) {
            if (list[j].product_name == list[i].product_name) {
                total_same++;
                if (j <= i) my_idx++;
            }
        }
        if (total_same > 1) {
            list[i].display_name = list[i].product_name + L" #" + std::to_wstring(my_idx);
        } else {
            list[i].display_name = list[i].product_name;
        }
        wchar_t buf[160];
        swprintf(buf, 160, L"%ls [0x%04X:0x%04X]", list[i].display_name.c_str(), list[i].vid, list[i].pid);
        list[i].label = buf;
    }
    return list;
}

bool S31UsbLink::open(const std::wstring &path, ULONG timeout_ms) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (hUsb_) { WinUsb_Free(hUsb_); hUsb_ = nullptr; }
    if (hFile_ != INVALID_HANDLE_VALUE) { CloseHandle(hFile_); hFile_ = INVALID_HANDLE_VALUE; }
    cur_path_.clear();
    cur_vid_ = 0;
    cur_pid_ = 0;
    cur_product_.clear();

    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;

    WINUSB_INTERFACE_HANDLE hu = nullptr;
    if (!WinUsb_Initialize(hf, &hu)) {
        CloseHandle(hf);
        return false;
    }
    WinUsb_SetPipePolicy(hu, S31_EP_OUT, PIPE_TRANSFER_TIMEOUT, sizeof(timeout_ms), &timeout_ms);
    WinUsb_SetPipePolicy(hu, S31_EP_IN,  PIPE_TRANSFER_TIMEOUT, sizeof(timeout_ms), &timeout_ms);

    hFile_ = hf;
    hUsb_  = hu;
    cur_path_ = path;
    std::wstring low = path;
    for (auto &ch : low) ch = (wchar_t)towlower(ch);
    cur_vid_ = parse_hex_tag(low, L"vid_");
    cur_pid_ = parse_hex_tag(low, L"pid_");
    cur_product_ = read_usb_product_string_from_handle(hu);
    if (cur_product_.empty()) cur_product_ = fallback_name_for_pid(cur_vid_, cur_pid_);
    return true;
}

void S31UsbLink::close() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (hUsb_) { WinUsb_Free(hUsb_); hUsb_ = nullptr; }
    if (hFile_ != INVALID_HANDLE_VALUE) { CloseHandle(hFile_); hFile_ = INVALID_HANDLE_VALUE; }
    cur_path_.clear();
    cur_vid_ = 0;
    cur_pid_ = 0;
    cur_product_.clear();
}

bool S31UsbLink::read_exact(uint8_t *dst, ULONG len) {
    ULONG got = 0;
    while (got < len) {
        ULONG n = 0;
        if (!WinUsb_ReadPipe(hUsb_, S31_EP_IN, dst + got, len - got, &n, nullptr) || n == 0) {
            return false;
        }
        got += n;
    }
    return true;
}

bool S31UsbLink::xfer(uint8_t op, uint32_t arg0, uint32_t arg1,
                      const void *tx_payload, uint16_t tx_len,
                      uint32_t *out_status, uint32_t *out_arg1,
                      void *rx_payload, uint16_t rx_cap, uint16_t *out_rx_len) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!hUsb_ || tx_len > S31_IAP_MAX_PAYLOAD) return false;

    std::vector<uint8_t> pkt(S31_IAP_HDR_SIZE + tx_len);
    const uint8_t seq = seq_++;
    s31_iap_hdr_t hdr{};
    hdr.magic[0] = S31_IAP_MAGIC0;
    hdr.magic[1] = S31_IAP_MAGIC1;
    hdr.op       = op;
    hdr.seq      = seq;
    hdr.arg0     = arg0;
    hdr.arg1     = arg1;
    hdr.len      = tx_len;
    memcpy(pkt.data(), &hdr, sizeof(hdr));
    if (tx_len && tx_payload) memcpy(pkt.data() + S31_IAP_HDR_SIZE, tx_payload, tx_len);

    ULONG written = 0;
    if (!WinUsb_WritePipe(hUsb_, S31_EP_OUT, pkt.data(), (ULONG)pkt.size(), &written, nullptr) ||
        written != (ULONG)pkt.size()) {
        return false;
    }

    s31_iap_hdr_t rh{};
    if (!read_exact(reinterpret_cast<uint8_t *>(&rh), sizeof(rh))) return false;
    if (rh.magic[0] != S31_IAP_MAGIC0 || rh.magic[1] != S31_IAP_MAGIC1 ||
        rh.op != (uint8_t)(op | 0x80u) || rh.seq != seq || rh.len > S31_IAP_MAX_PAYLOAD) {
        return false;
    }
    std::vector<uint8_t> rbuf(rh.len);
    if (rh.len > 0 && !read_exact(rbuf.data(), rh.len)) return false;

    if (out_status) *out_status = rh.arg0;
    if (out_arg1)   *out_arg1   = rh.arg1;
    if (out_rx_len) *out_rx_len = rh.len;
    if (rx_payload && rh.len > 0) {
        uint16_t cp = (rh.len < rx_cap) ? rh.len : rx_cap;
        memcpy(rx_payload, rbuf.data(), cp);
    }
    return true;
}

bool S31UsbLink::get_info(s31_iap_info_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_INFO, 0, 0, nullptr, 0, &st, nullptr, &out, sizeof(out), &rl) &&
           st == S31_ST_OK && rl >= sizeof(out);
}

bool S31UsbLink::get_slots(std::vector<s31_iap_slot_info_t> &out) {
    out.clear();
    uint8_t buf[S31_IAP_MAX_SLOTS * sizeof(s31_iap_slot_info_t)];
    uint32_t st = 1, cnt = 0; uint16_t rl = 0;
    if (!xfer(S31_OP_SLOT_LIST, 0, 0, nullptr, 0, &st, &cnt, buf, sizeof(buf), &rl) || st != S31_ST_OK) {
        return false;
    }
    size_t n = std::min<size_t>(cnt, rl / sizeof(s31_iap_slot_info_t));
    out.resize(n);
    if (n) memcpy(out.data(), buf, n * sizeof(s31_iap_slot_info_t));
    return true;
}

bool S31UsbLink::get_bt_status(s31_ctrl_bt_status_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_BT_STATUS, 0, 0, nullptr, 0, &st, nullptr, &out, sizeof(out), &rl) &&
           st == S31_ST_OK && rl >= sizeof(out);
}

bool S31UsbLink::get_sys_telem(s31_ctrl_sys_telem_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_SYS_TELEM, 0, 0, nullptr, 0, &st, nullptr, &out, sizeof(out), &rl) &&
           st == S31_ST_OK && rl >= sizeof(out);
}

bool S31UsbLink::get_ble_status(s31_ctrl_ble_status_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_BLE_STATUS, 0, 0, nullptr, 0, &st, nullptr, &out, sizeof(out), &rl) &&
           st == S31_ST_OK && rl >= sizeof(out);
}

bool S31UsbLink::get_bt_scan_list(std::vector<s31_ctrl_scan_entry_t> &out) {
    out.clear();
    uint8_t buf[12 * sizeof(s31_ctrl_scan_entry_t)];
    uint32_t st = 1, cnt = 0; uint16_t rl = 0;
    if (!xfer(S31_OP_BT_SCAN_LIST, 0, 0, nullptr, 0, &st, &cnt, buf, sizeof(buf), &rl) || st != S31_ST_OK)
        return false;
    size_t n = std::min<size_t>(cnt, rl / sizeof(s31_ctrl_scan_entry_t));
    out.resize(n);
    if (n) memcpy(out.data(), buf, n * sizeof(s31_ctrl_scan_entry_t));
    return true;
}

bool S31UsbLink::get_bt_mem_list(std::vector<s31_ctrl_mem_entry_t> &out) {
    out.clear();
    uint8_t buf[12 * sizeof(s31_ctrl_mem_entry_t)];
    uint32_t st = 1, cnt = 0; uint16_t rl = 0;
    if (!xfer(S31_OP_BT_MEM_LIST, 0, 0, nullptr, 0, &st, &cnt, buf, sizeof(buf), &rl) || st != S31_ST_OK)
        return false;
    size_t n = std::min<size_t>(cnt, rl / sizeof(s31_ctrl_mem_entry_t));
    out.resize(n);
    if (n) memcpy(out.data(), buf, n * sizeof(s31_ctrl_mem_entry_t));
    return true;
}

bool S31UsbLink::get_ble_scan_list(std::vector<s31_ctrl_ble_scan_entry_t> &out) {
    out.clear();
    uint8_t buf[12 * sizeof(s31_ctrl_ble_scan_entry_t)];
    uint32_t st = 1, cnt = 0; uint16_t rl = 0;
    if (!xfer(S31_OP_BLE_SCAN_LIST, 0, 0, nullptr, 0, &st, &cnt, buf, sizeof(buf), &rl) || st != S31_ST_OK)
        return false;
    size_t n = std::min<size_t>(cnt, rl / sizeof(s31_ctrl_ble_scan_entry_t));
    out.resize(n);
    if (n) memcpy(out.data(), buf, n * sizeof(s31_ctrl_ble_scan_entry_t));
    return true;
}

bool S31UsbLink::get_dsp_config(s31_dsp_config_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_DSP_GET, 0, 0, nullptr, 0, &st, nullptr, &out, sizeof(out), &rl) &&
           st == S31_ST_OK && rl == sizeof(out);
}

bool S31UsbLink::set_dsp_config(const s31_dsp_config_t &cfg) {
    uint32_t st = 1;
    return xfer(S31_OP_DSP_SET, 0, 0, &cfg, (uint16_t)sizeof(cfg), &st, nullptr, nullptr, 0, nullptr) &&
           st == S31_ST_OK;
}

bool S31UsbLink::save_dsp(uint32_t action) {
    uint32_t st = 1;
    return xfer(S31_OP_DSP_SAVE, action, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) &&
           st == S31_ST_OK;
}

bool S31UsbLink::get_dspv2_config(s31_dspv2_cfg_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_DSPV2_GET, 0, 0, nullptr, 0, &st, nullptr, &out, (uint16_t)sizeof(out), &rl) &&
           st == S31_ST_OK && rl == sizeof(out);
}

bool S31UsbLink::set_dspv2_config(const s31_dspv2_cfg_t &cfg) {
    uint32_t st = 1;
    return xfer(S31_OP_DSPV2_SET, 0, 0, &cfg, (uint16_t)sizeof(cfg), &st, nullptr, nullptr, 0, nullptr) &&
           st == S31_ST_OK;
}

bool S31UsbLink::save_dspv2(uint32_t action) {
    uint32_t st = 1;
    return xfer(S31_OP_DSPV2_SAVE, action, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) &&
           st == S31_ST_OK;
}

bool S31UsbLink::get_rx_status(s31_ctrl_rx_status_t &out) {
    uint32_t st = 1; uint16_t rl = 0;
    return xfer(S31_OP_RX_STATUS, 0, 0, nullptr, 0, &st, nullptr, &out, (uint16_t)sizeof(out), &rl) &&
           st == S31_ST_OK && rl >= sizeof(out);
}

bool S31UsbLink::rx_ctrl(uint32_t cmd, uint32_t val) {
    uint32_t st = 1;
    return xfer(S31_OP_RX_CTRL, cmd, val, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) &&
           st == S31_ST_OK;
}

bool S31UsbLink::exec_cli(const std::string &cmd, std::string *out_reply) {
    if (cmd.empty() || cmd.size() >= 150) return false;
    uint32_t st = 1;
    char rbuf[2048] = {0};
    uint16_t rl = 0;
    bool ok = xfer(S31_OP_CLI_EXEC, 0, 0, cmd.data(), (uint16_t)cmd.size(), &st, nullptr,
                   rbuf, (uint16_t)(sizeof(rbuf) - 1), &rl) && st == S31_ST_OK;
    if (ok && out_reply) {
        out_reply->assign(rbuf, rl);
    }
    return ok;
}

bool S31UsbLink::reboot_to_iap() {
    uint32_t st = 1;
    return xfer(S31_OP_LOADER, 0, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) && st == S31_ST_OK;
}

bool S31UsbLink::flash_firmware_bin(const std::wstring &bin_path,
                                    uint8_t slot_id, bool set_boot, bool run_after,
                                    ProgressCb cb, std::wstring &out_err) {
    HANDLE hf = CreateFileW(bin_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        out_err = L"无法打开固件文件";
        return false;
    }
    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 64 || fsz.QuadPart > 0x400000) {
        CloseHandle(hf);
        out_err = L"固件文件大小无效";
        return false;
    }
    const uint32_t total = (uint32_t)fsz.QuadPart;
    std::vector<uint8_t> image(total);
    DWORD rd = 0;
    if (!ReadFile(hf, image.data(), total, &rd, nullptr) || rd != total) {
        CloseHandle(hf);
        out_err = L"读取固件文件失败";
        return false;
    }
    CloseHandle(hf);

    if (cb) cb(2, L"计算 CRC32 / SHA-256 校验值...");
    s31_iap_begin_req_t breq{};
    breq.crc32 = s31_iap_crc32(image.data(), image.size());
    calc_sha256(image.data(), image.size(), breq.sha256);
    breq.has_sha256 = 1u;

    /* Find PID 0x31B0 Bootloader device */
    std::wstring iap_path;
    for (int retry = 0; retry < 20 && iap_path.empty(); retry++) {
        auto devs = enumerate_devices();
        for (const auto &d : devs) {
            if (d.pid == 0x31B0u) { iap_path = d.path; break; }
        }
        if (iap_path.empty()) Sleep(250);
    }
    if (iap_path.empty()) {
        out_err = L"未检测到 ESP32-S31 IAP Bootloader (PID 0x31B0)，请先点击“进入 IAP 模式”";
        return false;
    }

    S31UsbLink link;
    if (!link.open(iap_path, 15000)) {
        out_err = L"无法打开 WinUSB IAP 设备";
        return false;
    }

    if (cb) cb(5, L"正在擦除目标 Flash 槽位...");
    uint32_t st = 1;
    if (!link.xfer(S31_OP_BEGIN, slot_id, total, &breq, sizeof(breq), &st, nullptr, nullptr, 0, nullptr) ||
        st != S31_ST_OK) {
        wchar_t msg[128];
        swprintf(msg, 128, L"BEGIN 失败: %hs", status_name(st));
        out_err = msg;
        return false;
    }

    uint32_t off = 0;
    while (off < total) {
        uint16_t chunk = (uint16_t)std::min<uint32_t>(S31_IAP_MAX_PAYLOAD, total - off);
        if (!link.xfer(S31_OP_WRITE, off, 0, image.data() + off, chunk, &st, nullptr, nullptr, 0, nullptr) ||
            st != S31_ST_OK) {
            wchar_t msg[128];
            swprintf(msg, 128, L"写入偏移 0x%X 失败: %hs", off, status_name(st));
            out_err = msg;
            return false;
        }
        off += chunk;
        if (cb && ((off % (32u * 1024u) == 0u) || off == total)) {
            int pct = 5 + (int)((uint64_t)off * 90ULL / total);
            wchar_t msg[96];
            swprintf(msg, 96, L"正在写入 %u / %u KB...", off / 1024u, total / 1024u);
            cb(pct, msg);
        }
    }

    if (cb) cb(97, L"正在校验并提交镜像...");
    if (!link.xfer(S31_OP_COMMIT, set_boot ? 1u : 0u, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr) ||
        st != S31_ST_OK) {
        wchar_t msg[128];
        swprintf(msg, 128, L"COMMIT 校验失败: %hs", status_name(st));
        out_err = msg;
        return false;
    }

    if (run_after) {
        if (cb) cb(99, L"正在重启进入新固件...");
        (void)link.xfer(S31_OP_RUN, slot_id, 0, nullptr, 0, &st, nullptr, nullptr, 0, nullptr);
    }
    if (cb) cb(100, L"固件升级完成！");
    return true;
}
