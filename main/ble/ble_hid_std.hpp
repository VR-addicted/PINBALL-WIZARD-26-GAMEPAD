#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Standard Full 15-byte Gamepad Report for Android, Meta Quest 3 & PC (Dual Stick + Dual Trigger + D-Pad + 16 Buttons)
typedef struct __attribute__((packed)) {
    int16_t  left_stick_x;  // -32768 to +32767, 0 = center
    int16_t  left_stick_y;  // -32768 to +32767, 0 = center
    int16_t  right_stick_x; // -32768 to +32767, 0 = center
    int16_t  right_stick_y; // -32768 to +32767, 0 = center
    uint16_t brake;         // 0 (released) to 1023 (fully pressed) (Left Trigger)
    uint16_t throttle;      // 0 (released) to 1023 (fully pressed) (Right Trigger)
    uint8_t  dpad;          // 0=neutral, 1=up, 2=up-right, 3=right, 4=down-right, 5=down, 6=down-left, 7=left, 8=up-left
    uint16_t buttons;       // Usage Page 0x09 Button 1..16 (Standard Linux/Android/Quest BTN_ mapping)
} ble_gamepad_report_t;

// Standard Gamepad HID Button Bitmasks (Usage Page 0x09, Buttons 1..16 -> Android / Linux / Quest mappings)
#define GP_BTN_BIT_A        (1U << 0)   // Button 1:  BTN_A / A
#define GP_BTN_BIT_B        (1U << 1)   // Button 2:  BTN_B / B
#define GP_BTN_BIT_C        (1U << 2)   // Button 3:  BTN_C
#define GP_BTN_BIT_X        (1U << 3)   // Button 4:  BTN_X / X
#define GP_BTN_BIT_Y        (1U << 4)   // Button 5:  BTN_Y / Y
#define GP_BTN_BIT_Z        (1U << 5)   // Button 6:  BTN_Z
#define GP_BTN_BIT_LB       (1U << 6)   // Button 7:  BTN_TL / LB (Left Bumper)
#define GP_BTN_BIT_RB       (1U << 7)   // Button 8:  BTN_TR / RB (Right Bumper)
#define GP_BTN_BIT_LT       (1U << 8)   // Button 9:  BTN_TL2 / LT (Left Trigger Button)
#define GP_BTN_BIT_RT       (1U << 9)   // Button 10: BTN_TR2 / RT (Right Trigger Button)
#define GP_BTN_BIT_BACK     (1U << 10)  // Button 11: BTN_SELECT / Back
#define GP_BTN_BIT_START    (1U << 11)  // Button 12: BTN_START / Start
#define GP_BTN_BIT_HOME     (1U << 12)  // Button 13: BTN_MODE / Guide / Home
#define GP_BTN_BIT_LS       (1U << 13)  // Button 14: BTN_THUMBL / L3
#define GP_BTN_BIT_RS       (1U << 14)  // Button 15: BTN_THUMBR / R3

#define BLE_STD_HID_REPORT_MAP_LEN 243
extern const uint8_t s_ble_std_hid_report_map[BLE_STD_HID_REPORT_MAP_LEN];
extern const size_t  s_ble_std_hid_report_map_len;

#ifdef __cplusplus
}
#endif
