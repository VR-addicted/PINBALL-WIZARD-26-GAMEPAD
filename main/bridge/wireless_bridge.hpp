#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BRIDGE_TRANSPORT_SDIO = 0,
    BRIDGE_TRANSPORT_SPI  = 1,
    BRIDGE_TRANSPORT_UART = 2
} bridge_transport_t;

typedef struct {
    bool     ready;
    bool     slave_detected;
    char     fw_version[32];
    uint8_t  mac[6];
    char     transport_name[32];
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t err_count;
    char     last_error[64];
} bridge_status_t;

typedef enum {
    C6_CNC_CMD_NOOP          = 0x00,
    C6_CNC_CMD_GET_FW_INFO   = 0x01,
    C6_CNC_CMD_BLE_START_ADV = 0x10,
    C6_CNC_CMD_BLE_STOP_ADV  = 0x11,
    C6_CNC_CMD_BLE_UNPAIR    = 0x12,
    C6_CNC_CMD_BLE_WIPE_NVS  = 0x13,
    C6_CNC_CMD_BLE_SEND_HID  = 0x14,
    C6_CNC_CMD_WIFI_SET_PWR  = 0x20,
    C6_CNC_CMD_WIFI_SCAN     = 0x21,
    C6_CNC_CMD_HW_RESET      = 0xFE
} c6_cnc_cmd_t;

#ifdef __cplusplus
}

class IWirelessBridge {
public:
    virtual ~IWirelessBridge() = default;
    virtual esp_err_t init() = 0;
    virtual esp_err_t reset_coprocessor() = 0;
    virtual bool      is_ready() const = 0;
    virtual const bridge_status_t& get_status() const = 0;
    virtual esp_err_t query_coproc_fw_version(char *out_ver, size_t max_len) = 0;
    virtual esp_err_t get_mac(uint8_t *mac) = 0;
    virtual int       get_debug_logs(char out_logs[][80], int max_lines) = 0;
    virtual void      log_debug(const char *fmt, ...) = 0;

    // Co-Processor Command & Control (C&C) Interface
    virtual esp_err_t send_cnc_command(uint8_t cmd_id, const uint8_t *payload, size_t len) = 0;
    virtual esp_err_t start_ble_adv(const char *name, uint8_t profile, uint8_t vid_pid_idx) = 0;
    virtual esp_err_t stop_ble_adv(void) = 0;
    virtual esp_err_t unpair_remote_slot(uint8_t slot) = 0;
    virtual esp_err_t wipe_coproc_nvs(void) = 0;
};

class WirelessBridgeManager {
public:
    static esp_err_t        init(void);
    static IWirelessBridge* get_active_bridge(void);
    static void             set_active_bridge(IWirelessBridge *bridge);
};
#endif
