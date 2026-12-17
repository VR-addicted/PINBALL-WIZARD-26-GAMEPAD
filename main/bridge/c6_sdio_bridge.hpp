#pragma once

#include "wireless_bridge.hpp"
#include "driver/gpio.h"

// Guition JC4880P443C ESP32-P4 to ESP32-C6 SDIO Pin Definitions
#define C6_PIN_RESET  GPIO_NUM_54 // Active-HIGH Reset for ESP32-C6
#define C6_PIN_CLK    GPIO_NUM_18 // SDIO Clock (40 MHz)
#define C6_PIN_CMD    GPIO_NUM_19 // SDIO Command
#define C6_PIN_D0     GPIO_NUM_14 // SDIO Data 0
#define C6_PIN_D1     GPIO_NUM_15 // SDIO Data 1
#define C6_PIN_D2     GPIO_NUM_16 // SDIO Data 2
#define C6_PIN_D3     GPIO_NUM_17 // SDIO Data 3

class C6SdioBridge : public IWirelessBridge {
public:
    C6SdioBridge();
    virtual ~C6SdioBridge() = default;

    esp_err_t init() override;
    esp_err_t reset_coprocessor() override;
    bool      is_ready() const override;
    const bridge_status_t& get_status() const override;
    esp_err_t query_coproc_fw_version(char *out_ver, size_t max_len) override;
    esp_err_t get_mac(uint8_t *mac) override;
    int       get_debug_logs(char out_logs[][80], int max_lines) override;
    void      log_debug(const char *fmt, ...) override;

    // Co-Processor Command & Control (C&C) Overrides
    esp_err_t send_cnc_command(uint8_t cmd_id, const uint8_t *payload, size_t len) override;
    esp_err_t start_ble_adv(const char *name, uint8_t profile, uint8_t vid_pid_idx) override;
    esp_err_t stop_ble_adv(void) override;
    esp_err_t unpair_remote_slot(uint8_t slot) override;
    esp_err_t wipe_coproc_nvs(void) override;

    static C6SdioBridge& instance();

private:
    bridge_status_t m_status;
    char            m_logs[16][80];
    int             m_log_head;
    int             m_log_count;
};
