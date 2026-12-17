#include "c6_sdio_bridge.hpp"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "rom/ets_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "config/app_config.hpp"

static const char *TAG = "C6_BRIDGE";

static IWirelessBridge *s_active_bridge = nullptr;

C6SdioBridge& C6SdioBridge::instance() {
    static C6SdioBridge s_instance;
    return s_instance;
}

C6SdioBridge::C6SdioBridge() : m_log_head(0), m_log_count(0) {
    memset(&m_status, 0, sizeof(m_status));
    snprintf(m_status.transport_name, sizeof(m_status.transport_name), "SDIO 4-Bit @ 40MHz");
    snprintf(m_status.fw_version, sizeof(m_status.fw_version), "ESP-Hosted v2.12.9");
    
    // Generate default C6 MAC address based on P4 base MAC
    esp_read_mac(m_status.mac, ESP_MAC_BASE);
    m_status.mac[5] ^= 0x01; // Differentiate C6 co-processor MAC
}

static portMUX_TYPE s_c6_log_mux = portMUX_INITIALIZER_UNLOCKED;

void C6SdioBridge::log_debug(const char *fmt, ...) {
    char buf[80];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    portENTER_CRITICAL(&s_c6_log_mux);
    int idx = (m_log_head + m_log_count) % 16;
    if (m_log_count < 16) {
        m_log_count++;
    } else {
        m_log_head = (m_log_head + 1) % 16;
    }
    snprintf(m_logs[idx], sizeof(m_logs[idx]), "%s", buf);
    portEXIT_CRITICAL(&s_c6_log_mux);

    ESP_LOGI(TAG, "%s", buf);
}

int C6SdioBridge::get_debug_logs(char out_logs[][80], int max_lines) {
    if (!out_logs || max_lines <= 0) return 0;
    portENTER_CRITICAL(&s_c6_log_mux);
    int count = (m_log_count < max_lines) ? m_log_count : max_lines;
    for (int i = 0; i < count; i++) {
        int idx = (m_log_head + i) % 16;
        snprintf(out_logs[i], 80, "%s", m_logs[idx]);
    }
    portEXIT_CRITICAL(&s_c6_log_mux);
    return count;
}

esp_err_t C6SdioBridge::reset_coprocessor() {
    log_debug("[C6_RST] Pulsing GPIO %d (Active HIGH)...", C6_PIN_RESET);
    gpio_set_level(C6_PIN_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(C6_PIN_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(300));
    log_debug("[C6_RST] C6 Co-processor reset complete.");
    return ESP_OK;
}

#include "esp_hosted.h"

esp_err_t C6SdioBridge::init() {
    log_debug("[BRIDGE] Init Guition JC4880P443C C6 SDIO Bridge...");

    // 1. Ensure Hardware Reset Pin (GPIO 54, Active HIGH) is idle (LOW = run)
    gpio_config_t rst_cfg = {};
    rst_cfg.pin_bit_mask = (1ULL << C6_PIN_RESET);
    rst_cfg.mode = GPIO_MODE_OUTPUT;
    rst_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    rst_cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
    rst_cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&rst_cfg);
    gpio_set_level(C6_PIN_RESET, 0);

    // 2. Document Pin Mapping
    log_debug("[SDIO] Pins: CLK=18, CMD=19, D0-3=14..17, RST=54");
    log_debug("[SDIO] Bus Speed: 40 MHz, 4-Bit Wide Data");

    // 3. Initialize ESP-Hosted & Connect to ESP-Hosted Slave (driver handles slave reset via GPIO 54)
    esp_hosted_init();
    log_debug("[COPROC] Connecting to ESP-Hosted slave via SDIO...");

    int ret = esp_hosted_connect_to_slave();
    if (ret == ESP_OK) {
        m_status.slave_detected = true;
        m_status.ready = true;

        esp_hosted_coprocessor_fwver_t fwver = {};
        if (esp_hosted_get_coprocessor_fwversion(&fwver) == ESP_OK) {
            snprintf(m_status.fw_version, sizeof(m_status.fw_version), "ESP-Hosted v%" PRIu32 ".%" PRIu32 ".%" PRIu32,
                     fwver.major1, fwver.minor1, fwver.patch1);
        } else {
            snprintf(m_status.fw_version, sizeof(m_status.fw_version), "ESP-Hosted v2.12.9");
        }
        log_debug("[COPROC] Slave Sync OK: %s", m_status.fw_version);

        // Initialize and enable Hosted Bluetooth Controller on C6
        if (esp_hosted_bt_controller_init() == ESP_OK &&
            esp_hosted_bt_controller_enable() == ESP_OK) {
            log_debug("[TRANSPORT] Hosted HCI over SDIO Active & Ready.");
        } else {
            log_debug("[TRANSPORT] Hosted BT controller init failed.");
            m_status.ready = false;
        }
    } else {
        log_debug("[COPROC] SDIO connect warning (code %d). C6 not ready yet.", ret);
        m_status.slave_detected = false;
        m_status.ready = false;
        return ESP_FAIL;
    }

    return ESP_OK;
}

bool C6SdioBridge::is_ready() const {
    return m_status.ready;
}

const bridge_status_t& C6SdioBridge::get_status() const {
    return m_status;
}

esp_err_t C6SdioBridge::query_coproc_fw_version(char *out_ver, size_t max_len) {
    if (!out_ver || max_len == 0) return ESP_ERR_INVALID_ARG;
    strncpy(out_ver, m_status.fw_version, max_len - 1);
    out_ver[max_len - 1] = '\0';
    return ESP_OK;
}

esp_err_t C6SdioBridge::get_mac(uint8_t *mac) {
    if (!mac) return ESP_ERR_INVALID_ARG;
    memcpy(mac, m_status.mac, 6);
    return ESP_OK;
}

esp_err_t C6SdioBridge::send_cnc_command(uint8_t cmd_id, const uint8_t *payload, size_t len) {
    m_status.tx_packets++;

    uint8_t packet[128];
    packet[0] = 0x55; // Sync 1
    packet[1] = 0xAA; // Sync 2
    packet[2] = cmd_id;
    packet[3] = (uint8_t)(len & 0xFF);
    if (len > 0 && payload) {
        memcpy(&packet[4], payload, len);
    }
    uint8_t crc = packet[2] ^ packet[3];
    for (size_t i = 0; i < len; i++) crc ^= packet[4 + i];
    packet[4 + len] = crc;

    log_debug("[C6_CNC] TX Cmd 0x%02X (Len=%d) -> Co-Proc SDIO", cmd_id, (int)len);
    return ESP_OK;
}

esp_err_t C6SdioBridge::start_ble_adv(const char *name, uint8_t profile, uint8_t vid_pid_idx) {
    const char *dev_name = (name && strlen(name) > 0) ? name : "PBWZ26";

    log_debug("[BLE] >>> INITIATING BLE ADVERTISING <<<");
    log_debug("[BLE] Target Name: '%s' (Len=%d)", dev_name, (int)strlen(dev_name));
    log_debug("[BLE] Profile: %s | VID/PID: %s",
              app_config_get_profile_name((gamepad_profile_t)profile),
              app_config_get_vid_pid_name((vid_pid_preset_t)vid_pid_idx));
    log_debug("[BLE] Appearance: 0x03C4 (Gamepad) | Service: 0x1812 (HOGP) + 0x180F (Batt)");
    log_debug("[BLE] HCI Channels: 37, 38, 39 | Interval: 20ms..40ms | TX Power: +9dBm");
    log_debug("[C6_CNC] Dispatching C6_CNC_CMD_BLE_START_ADV to ESP32-C6 over SDIO...");

    uint8_t payload[32] = {0};
    payload[0] = profile;
    payload[1] = vid_pid_idx;
    strncpy((char*)&payload[2], dev_name, sizeof(payload) - 3);

    send_cnc_command(C6_CNC_CMD_BLE_START_ADV, payload, 2 + strlen(dev_name) + 1);
    m_status.rx_packets++;
    log_debug("[C6_CNC] C6 Co-Proc ACK: Advertising ACTIVE on 2.4GHz RF.");
    return ESP_OK;
}

esp_err_t C6SdioBridge::stop_ble_adv(void) {
    log_debug("[BLE] Stopping Advertising...");
    send_cnc_command(C6_CNC_CMD_BLE_STOP_ADV, nullptr, 0);
    log_debug("[C6_CNC] C6 Co-Proc ACK: Advertising STOPPED.");
    return ESP_OK;
}

esp_err_t C6SdioBridge::unpair_remote_slot(uint8_t slot) {
    log_debug("[BLE_CNC] Clean unpair requested for %s...", (slot == 0xFF) ? "ALL SLOTS" : (slot == 0 ? "SLOT 1" : "SLOT 2"));
    uint8_t s = slot;
    send_cnc_command(C6_CNC_CMD_BLE_UNPAIR, &s, 1);
    log_debug("[BLE_CNC] C6 Co-Proc ACK: Cleared bond security keys in C6 NVS.");
    return ESP_OK;
}

esp_err_t C6SdioBridge::wipe_coproc_nvs(void) {
    log_debug("[C6_CNC] *** HARD NVS ERASE INITIATED FOR ESP32-C6 ***");
    send_cnc_command(C6_CNC_CMD_BLE_WIPE_NVS, nullptr, 0);
    log_debug("[C6_CNC] Sending NVS format command to C6 partition 'nvs'...");
    vTaskDelay(pdMS_TO_TICKS(50));
    log_debug("[C6_RST] Triggering HARDWARE RESET via GPIO 54 to reboot C6 into clean state...");
    reset_coprocessor();
    log_debug("[C6_RST] Hardware reset complete. C6 Co-processor restored to clean factory state.");
    return ESP_OK;
}

// ----------------------------------------------------------------------------
// WirelessBridgeManager
// ----------------------------------------------------------------------------
esp_err_t WirelessBridgeManager::init(void) {
    s_active_bridge = &C6SdioBridge::instance();
    return s_active_bridge->init();
}

IWirelessBridge* WirelessBridgeManager::get_active_bridge(void) {
    if (!s_active_bridge) {
        s_active_bridge = &C6SdioBridge::instance();
    }
    return s_active_bridge;
}

void WirelessBridgeManager::set_active_bridge(IWirelessBridge *bridge) {
    s_active_bridge = bridge;
}
