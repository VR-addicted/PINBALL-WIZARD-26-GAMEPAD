#pragma once

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Official 20-byte Xbox 360 Controller USB Input Report
typedef struct __attribute__((packed)) {
    uint8_t  msg_type; // Always 0x00
    uint8_t  length;   // Always 0x14 (20 bytes)
    uint8_t  dpad_buttons; // Bit0=Up, Bit1=Down, Bit2=Left, Bit3=Right, Bit4=Start, Bit5=Back, Bit6=L3, Bit7=R3
    uint8_t  main_buttons; // Bit0=LB, Bit1=RB, Bit2=Xbox, Bit3=Dummy, Bit4=A, Bit5=B, Bit6=X, Bit7=Y
    uint8_t  trigger_l;    // 0..255
    uint8_t  trigger_r;    // 0..255
    int16_t  thumb_lx;     // -32768..32767
    int16_t  thumb_ly;     // -32768..32767
    int16_t  thumb_rx;     // -32768..32767
    int16_t  thumb_ry;     // -32768..32767
    uint8_t  reserved[6];  // 0x00 padding
} xinput_gamepad_report_t;

class UsbXInput {
public:
    static esp_err_t init(uint16_t vid = 0x045E, uint16_t pid = 0x028E);
    static esp_err_t send_report(const xinput_gamepad_report_t *report);
    static bool      is_ready(void);
};

#ifdef __cplusplus
}
#endif
