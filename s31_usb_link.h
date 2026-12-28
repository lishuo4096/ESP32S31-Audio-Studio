#pragma once
/*
 * WinUSB Multi-Device Link for ESP32-S31 USB Audio Dongle (TX / RX / IAP Bootloader)
 * Talks directly to the driverless MS OS 2.0 WinUSB Bulk interface
 * ({7E2A91B4-4F62-4C31-A8D5-E31B00000001}) — zero COM port contention!
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winusb.h>
#include <cstdint>
#include <string>
#include <vector>
#include <mutex>
#include <functional>

#include "proto/s31_iap_proto.h"
#include "proto/s31_ctrl_proto.h"

struct S31DeviceEntry {
    std::wstring path;
    uint16_t     vid = 0;
    uint16_t     pid = 0;
    std::wstring product_name; /* Real USB iProduct string (e.g., "ESP32S31 USB Dongle TX") */
    std::wstring display_name; /* Deduplicated display name (appends " #1"/" #2" if multiple) */
    std::wstring label;        /* Full label with VID/PID for Device page */
};

class S31UsbLink {
public:
    S31UsbLink() = default;
    ~S31UsbLink() { close(); }

    static std::vector<S31DeviceEntry> enumerate_devices();

    bool open(const std::wstring &path, ULONG timeout_ms = 800);
    void close();
    bool is_open() const { return hUsb_ != nullptr; }
    const std::wstring &current_path() const { return cur_path_; }
    uint16_t current_vid() const { return cur_vid_; }
    uint16_t current_pid() const { return cur_pid_; }
    const std::wstring &current_product_name() const { return cur_product_; }

    bool xfer(uint8_t op, uint32_t arg0, uint32_t arg1,
              const void *tx_payload, uint16_t tx_len,
              uint32_t *out_status, uint32_t *out_arg1,
              void *rx_payload, uint16_t rx_cap, uint16_t *out_rx_len);

    /* High-level typed RPC wrappers */
    bool get_info(s31_iap_info_t &out);
    bool get_slots(std::vector<s31_iap_slot_info_t> &out);
    bool get_bt_status(s31_ctrl_bt_status_t &out);
    bool get_sys_telem(s31_ctrl_sys_telem_t &out);
    bool get_ble_status(s31_ctrl_ble_status_t &out);
    bool get_bt_scan_list(std::vector<s31_ctrl_scan_entry_t> &out);
    bool get_bt_mem_list(std::vector<s31_ctrl_mem_entry_t> &out);
    bool get_ble_scan_list(std::vector<s31_ctrl_ble_scan_entry_t> &out);
    bool get_dsp_config(s31_dsp_config_t &out);
    bool set_dsp_config(const s31_dsp_config_t &cfg);
    bool save_dsp(uint32_t action); /* 0=save NVS, 1=reset flat, 2=load NVS */
    bool get_dspv2_config(s31_dspv2_cfg_t &out);
    bool set_dspv2_config(const s31_dspv2_cfg_t &cfg);
    bool save_dspv2(uint32_t action); /* 0=save NVS, 1=reset defaults, 2=load NVS */
    bool get_rx_status(s31_ctrl_rx_status_t &out);
    bool rx_ctrl(uint32_t cmd, uint32_t val);
    bool exec_cli(const std::string &cmd, std::string *out_reply = nullptr);
    bool reboot_to_iap();

    /* Complete WinUSB IAP flasher (works directly on PID 0x31B0 IAP Bootloader) */
    using ProgressCb = std::function<void(int pct, const std::wstring &msg)>;
    static bool flash_firmware_bin(const std::wstring &bin_path,
                                   uint8_t slot_id, bool set_boot, bool run_after,
                                   ProgressCb cb, std::wstring &out_err);

    static const char *status_name(uint32_t st);

private:
    bool read_exact(uint8_t *dst, ULONG len);

    mutable std::mutex      mtx_;
    HANDLE                  hFile_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE hUsb_  = nullptr;
    uint8_t                 seq_   = 1;
    std::wstring            cur_path_;
    uint16_t                cur_vid_ = 0;
    uint16_t                cur_pid_ = 0;
    std::wstring            cur_product_;
};
