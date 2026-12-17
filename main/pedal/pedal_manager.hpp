#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "pbwz_pedal_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PEDAL_CONFIG_FILE "/littlefs/pedal_cfg.bin"
#define PEDAL_STORAGE_MAGIC 0x5042575A // 'PBWZ'

// Target button mapping for the Foot Pedal
typedef enum {
    PEDAL_MAP_BUTTON_X = 0, // Default: Button X
    PEDAL_MAP_FLIPPER_L= 1, // Left Flipper (LB)
    PEDAL_MAP_BUTTON_A = 2, // Front Right (A)
    PEDAL_MAP_BUTTON_B = 3, // Front Left (B)
    PEDAL_MAP_COUNT    = 4
} pedal_map_target_t;

class PedalManager {
public:
    static esp_err_t init(void);
    static void      update(void);

    // C6 Wi-Fi Peer-to-Peer AP & UDP Server
    static esp_err_t start_radio(void);
    static esp_err_t stop_radio(void);

    // Pairing & Link Controls
    static void      start_pairing(uint32_t timeout_s = 30);
    static void      cancel_pairing(void);
    static void      unpair(void);

    // Packet Ingestion (from ESP-NOW / C6 Radio Bridge)
    static void      handle_rx_packet(const uint8_t *mac, const uint8_t *data, size_t len, int8_t rssi = -50);

    // State Getters
    static bool      is_pairing(void);
    static uint8_t   get_pairing_remaining_s(void);
    static bool      is_connected(void);
    static bool      is_pressed(void);
    static float     get_battery_voltage(void);
    static int8_t    get_rssi(void);
    static uint32_t  get_last_heartbeat_ms_ago(void);
    static uint32_t  get_avg_heartbeat_interval_ms(void);
    static void      get_peer_mac_str(char *out_mac, size_t max_len);

    // New C&C Telemetry Fields
    static uint32_t  get_click_counter(void);
    static uint16_t  get_firmware_version(void);
    static uint32_t  get_packet_count(void);
    static uint32_t  get_lost_packet_count(void);
    static float     get_packet_loss_percent(void);

    // Remap Target (0 = X, 1 = LB, 2 = A, 3 = B)
    static pedal_map_target_t get_remap_target(void);
    static void               cycle_remap_target(void);
    static const char*        get_remap_target_name(void);

    // Diagnostic Logs
    static int       get_debug_logs(char out_logs[][80], int max_lines);
    static void      log_debug(const char *fmt, ...);
};

#ifdef __cplusplus
}
#endif
