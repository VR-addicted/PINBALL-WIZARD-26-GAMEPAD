#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "ble_hid_std.hpp"
#include "config/app_config.hpp"
#include "bridge/wireless_bridge.hpp"
#include "pbwz_pedal_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_SLOT_1    0
#define BLE_SLOT_2    1
#define BLE_SLOT_3    2
#define BLE_SLOT_4    3
#define BLE_SLOT_MAX  4

// Hybrid C&C Custom GATT Service & Characteristic UUIDs (G29-Bridge Architecture)
#define BLE_UUID_CC_SERVICE       0xFF00 // Custom C&C Command & Control Service
#define BLE_UUID_CC_CHAR_TX       0xFF01 // Notify: ESP -> Android Companion App
#define BLE_UUID_CC_CHAR_RX       0xFF02 // Write:  Android Companion App -> ESP

// C&C Protocol Opcodes (Matches G29-Bridge Master Architecture)
typedef enum {
    CC_OP_STOP_TELEMETRY   = 0x00, // App -> ESP: Pause telemetry stream (0.0% CPU overhead)
    CC_OP_START_TELEMETRY  = 0x01, // App -> ESP: Start telemetry stream
    CC_OP_NOTIFY_TELEMETRY = 0x01, // ESP -> App: Telemetry packet
    CC_OP_GET_FW_VERSION   = 0x06, // App -> ESP: Request Firmware & Protocol Version
    CC_OP_NOTIFY_FW_VER    = 0x06, // ESP -> App: Firmware & Protocol Version payload
    CC_OP_TERMINAL_INPUT   = 0x10, // App -> ESP: ASCII Command input
    CC_OP_TERMINAL_OUTPUT  = 0x10, // ESP -> App: ASCII Stream response
    CC_OP_SLOT_STATUS      = 0x30, // ESP -> App: Slot 1/2 state, MAC, bond state
    CC_OP_PEDAL_STATUS     = 0x40  // ESP -> App: ESP-NOW Foot Pedal state, battery, RSSI
} cc_opcode_t;

// C&C Telemetry Packet Structure (32 bytes)
typedef struct __attribute__((packed)) {
    uint8_t  opcode;         // 0x01 (NOTIFY_TELEMETRY)
    uint8_t  conn_flags;     // Bit 0 = BLE Conn, Bit 1 = USB Conn, Bit 2 = Pedal Conn
    uint16_t buttons;        // Current pressed buttons
    float    pitch;          // QMI8658 Pitch
    float    roll;           // QMI8658 Roll
    float    pedal_battery;  // Foot pedal battery voltage
    int8_t   pedal_rssi;     // Foot pedal RSSI
    uint8_t  active_slot;    // 0 = Bank 1, 1 = Bank 2
    uint8_t  reserved[14];   // Future expansions
} cc_telemetry_packet_t;

typedef struct {
    bool     has_bond;
    uint8_t  mac[6];
    uint8_t  addr_type;
    char     name[32];
    uint8_t  mac_salt;
    int8_t   map_idx; // Assigned profile map index (0..15), or -1 if no map assigned
} ble_slot_state_t;

class BleManager {
public:
    static void      load_slots(void);
    static esp_err_t init(void);
    static bool      is_ready(void);
    static void      switch_slot(uint8_t slot);
    static void      activate_profile_slot(uint8_t slot, const char *dev_name);
    static void      start_pairing(void);
    static void      start_pairing_slot(uint8_t slot);
    static void      stop_advertising(void);
    static void      disconnect(void);
    static void      clean_bonds(int slot_selection); // 1 = Slot 1, 2 = Slot 2, 0 = All
    static void      delete_all_bonds(void);
    static void      delete_nvs(void);
    static void      unpair_slot(uint8_t slot);

    static bool      is_connected(void);
    static bool      is_subscribed(void);
    static bool      is_pairing(void);
    static uint8_t   get_active_slot(void);
    static uint8_t   get_pairing_remaining_s(void);
    static const ble_slot_state_t* get_slot_state(uint8_t slot);
    static int8_t    get_slot_map(uint8_t slot);
    static void      set_slot_map(uint8_t slot, int8_t map_idx);
    static void      get_slot_mac_str(uint8_t slot, char *out_str, size_t max_len);
    static uint32_t  get_tx_packet_count(void);
    static const char* get_device_name(void);
    static void        set_device_name(const char *name);

    // Standard Gamepad & Composite Keyboard Output
    static esp_err_t send_gamepad_report(const ble_gamepad_report_t *report);
    static esp_err_t send_keyboard_report(const uint8_t *report8);

    // Bluetooth Output Report Tracking (Rumble & Host Feedback Diagnostics)
    static uint32_t  get_output_packet_count(void);
    static uint16_t  get_last_output_report(uint8_t *out_buf, size_t max_len, uint16_t *out_report_id, int64_t *out_time_us);

    // Hybrid C&C Data Channel (for future Android Companion App)
    static bool      is_cc_telemetry_active(void);
    static void      set_cc_telemetry_active(bool active);
    static esp_err_t send_cc_telemetry(uint16_t buttons, float pitch, float roll, float pedal_bat, int8_t pedal_rssi);
    static void      handle_cc_command(uint8_t opcode, const uint8_t *data, size_t len);
};

#ifdef __cplusplus
}
#endif
