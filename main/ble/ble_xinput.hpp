#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Xbox Wireless Controller BLE Input Report Structure
typedef struct __attribute__((packed)) {
    int16_t  left_stick_x;  // -32768 to 32767
    int16_t  left_stick_y;  // -32768 to 32767
    int16_t  right_stick_x; // -32768 to 32767
    int16_t  right_stick_y; // -32768 to 32767
    uint16_t trigger_l;     // 0 to 1023
    uint16_t trigger_r;     // 0 to 1023
    uint8_t  dpad;          // 1=up, 2=up-right, 3=right, ..., 8=up-left, 0=neutral
    uint16_t buttons;       // Bit0=A, Bit1=B, Bit2=X, Bit3=Y, Bit4=LB, Bit5=RB, Bit6=View, Bit7=Menu, Bit8=Xbox, Bit9=L-Thumb, Bit10=R-Thumb, Bit11=Share
} ble_xbox_report_t;

extern const uint8_t s_ble_xbox_report_map[];
extern const size_t  s_ble_xbox_report_map_len;

#ifdef __cplusplus
}
#endif
